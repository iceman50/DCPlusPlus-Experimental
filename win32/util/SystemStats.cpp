/* Copyright (C) 2026 iceman50. GPL-3.0-or-later. */
#include "stdafx.h"
#include <win32/util/SystemStats.h>

#include <win32/util/ShellActions.h>

#include <dcpp/connection/socket/Socket.h>
#include <dcpp/core/io/File.h>
#include <dcpp/core/io/db/SQLiteDB.h>
#include <dcpp/core/version.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/transfer/download/DownloadManager.h>
#include <dcpp/transfer/upload/UploadManager.h>
#include <dcpp/util/Util.h>

#include <bzlib.h>
#include <dxgi.h>
#include <maxminddb.h>
#include <miniupnpc/miniupnpc.h>
#include <openssl/opensslv.h>
#include <zlib.h>
#include <zstd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace SystemStats {
namespace {
using namespace dcpp;

typedef StatsTemplate::Values Values;

// Registry and device strings: no control characters, no runs of spaces, no padding.
string tidy(string value) {
	string result;
	bool space = true;
	for(const char c: value) {
		if(static_cast<unsigned char>(c) <= ' ') {
			if(!space) result += ' ';
			space = true;
		} else {
			result += c;
			space = false;
		}
	}
	if(!result.empty() && result.back() == ' ') result.pop_back();
	return result;
}

string bytes(uint64_t value) { return Util::formatBytes(static_cast<int64_t>(value)); }

string number(uint64_t value) { return std::to_string(value); }

string nativeBits() {
	SYSTEM_INFO info {};
	GetNativeSystemInfo(&info);
	switch(info.wProcessorArchitecture) {
	case PROCESSOR_ARCHITECTURE_AMD64:
	case PROCESSOR_ARCHITECTURE_ARM64:
	case PROCESSOR_ARCHITECTURE_IA64: return "64-bit";
	default: return "32-bit";
	}
}

string registryString(const wchar_t* path, const wchar_t* name) {
	wchar_t buffer[256] {};
	DWORD size = sizeof(buffer) - sizeof(wchar_t);
	if(RegGetValueW(HKEY_LOCAL_MACHINE, path, name, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) return string();
	return tidy(Text::fromT(buffer));
}

bool registryNumber(const wchar_t* path, const wchar_t* name, DWORD& value) {
	DWORD size = sizeof(value);
	return RegGetValueW(HKEY_LOCAL_MACHINE, path, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS;
}

// "Windows 11 Version 24H2 Professional 64-bit (build 26100.2605)". The version comes from RtlGetVersion, which
// (unlike GetVersionEx) is not lied to when the program is not manifested for the newest Windows.
string windowsVersion() {
	OSVERSIONINFOEXW info {};
	info.dwOSVersionInfoSize = sizeof(info);
	using VersionFn = LONG (WINAPI*)(OSVERSIONINFOW*);
	VersionFn version = nullptr;
	const auto module = GetModuleHandleW(L"ntdll.dll");
	const auto proc = module ? GetProcAddress(module, "RtlGetVersion") : nullptr;
	static_assert(sizeof(version) == sizeof(proc), "Function pointer size");
	std::memcpy(&version, &proc, sizeof(version));
	if(!version || version(reinterpret_cast<OSVERSIONINFOW*>(&info)) != 0) return "Windows " + nativeBits();

	string name;
	if(info.wProductType != VER_NT_WORKSTATION) name = "Windows Server";
	else if(info.dwMajorVersion == 10) name = info.dwBuildNumber >= 22000 ? "Windows 11" : "Windows 10";
	else name = "Windows " + std::to_string(info.dwMajorVersion) + "." + std::to_string(info.dwMinorVersion);

	const wchar_t* key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
	auto display = registryString(key, L"DisplayVersion");
	if(display.empty()) display = registryString(key, L"ReleaseId");
	const auto edition = windowsEditionName(registryString(key, L"EditionID"), info.dwBuildNumber);
	DWORD revision = 0;
	const bool hasRevision = registryNumber(key, L"UBR", revision);

	string result = name;
	if(!display.empty()) result += " Version " + display;
	if(!edition.empty()) result += " " + edition;
	result += " " + nativeBits() + " (build " + std::to_string(info.dwBuildNumber) +
		(hasRevision ? "." + std::to_string(revision) : string()) + ")";
	return result;
}

struct Cpu {
	string name = "Unknown CPU";
	string clock = "Unknown";
	unsigned cores = 0, threads = 0;
};

Cpu cpuInfo() {
	Cpu cpu;
	const wchar_t* key = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
	const auto name = registryString(key, L"ProcessorNameString");
	if(!name.empty()) cpu.name = name;
	DWORD mhz = 0;
	if(registryNumber(key, L"~MHz", mhz) && mhz) cpu.clock = Util::toString(double(mhz) / 1000) + " GHz";

	// One record per physical core, across all processor groups. Count masks separately so SMT threads are
	// never mislabeled as physical cores.
	DWORD length = 0;
	GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &length);
	vector<uint8_t> data(length);
	unsigned threads = 0;
	if(length && GetLogicalProcessorInformationEx(RelationProcessorCore,
		reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(data.data()), &length)) {
		for(size_t offset = 0; offset + offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Processor) <= length;) {
			const auto record = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(data.data() + offset);
			if(!record->Size || record->Size > length - offset) break;
			if(record->Relationship == RelationProcessorCore) {
				++cpu.cores;
				for(WORD group = 0; group < record->Processor.GroupCount; ++group)
					for(auto mask = record->Processor.GroupMask[group].Mask; mask; mask &= mask - 1) ++threads;
			}
			offset += record->Size;
		}
	}
	cpu.threads = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
	if(!cpu.threads) cpu.threads = threads;
	return cpu;
}

struct Gpu {
	string name;
	string memory;
};

vector<Gpu> gpuInfo() {
	vector<Gpu> result;
	const auto module = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if(!module) return result;
	using FactoryFn = HRESULT (WINAPI*)(REFIID, void**);
	FactoryFn create = nullptr;
	const auto proc = GetProcAddress(module, "CreateDXGIFactory");
	static_assert(sizeof(create) == sizeof(proc), "Function pointer size");
	std::memcpy(&create, &proc, sizeof(create));
	IDXGIFactory* factory = nullptr;
	if(create && SUCCEEDED(create(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory)))) {
		for(UINT index = 0; index < 16; ++index) {
			IDXGIAdapter* adapter = nullptr;
			if(factory->EnumAdapters(index, &adapter) != S_OK) break;
			DXGI_ADAPTER_DESC desc {};
			if(SUCCEEDED(adapter->GetDesc(&desc))) {
				// Microsoft's software renderer isn't a physical GPU.
				if(!(desc.VendorId == 0x1414 && desc.DeviceId == 0x8c))
					result.push_back({ tidy(Text::fromT(desc.Description)), bytes(desc.DedicatedVideoMemory) });
			}
			adapter->Release();
		}
		factory->Release();
	}
	FreeLibrary(module);
	return result;
}

struct Drive {
	string path;
	uint64_t free = 0, total = 0;
	bool removable = false;
	bool mounted = false;
};

// Every local volume the way BDC++ found them (by volume, so folder mount points count too). Optical drives
// and network drives are left out, and so is a drive with no media in it.
vector<Drive> localDrives() {
	vector<Drive> result;
	// An empty card reader must fail quietly instead of showing a "no disk" prompt.
	DWORD oldMode = 0;
	const bool modeSet = SetThreadErrorMode(SEM_FAILCRITICALERRORS, &oldMode) != FALSE;
	wchar_t volume[MAX_PATH] {};
	const auto handle = FindFirstVolumeW(volume, MAX_PATH);
	if(handle != INVALID_HANDLE_VALUE) {
		do {
			const auto type = GetDriveTypeW(volume);
			if(type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
			ULARGE_INTEGER available {}, total {}, free {};
			if(!GetDiskFreeSpaceExW(volume, &available, &total, &free) || !total.QuadPart) continue;

			Drive drive;
			drive.free = free.QuadPart;
			drive.total = total.QuadPart;
			drive.removable = type == DRIVE_REMOVABLE;
			// A multi-string of mount points; the first is the one shown. Volumes without one (recovery
			// partitions, for instance) count towards the storage total but are not listed.
			vector<wchar_t> names(MAX_PATH);
			DWORD needed = 0;
			if(!GetVolumePathNamesForVolumeNameW(volume, names.data(), static_cast<DWORD>(names.size()), &needed) &&
				GetLastError() == ERROR_MORE_DATA && needed > names.size() && needed < 65536) {
				names.resize(needed);
				GetVolumePathNamesForVolumeNameW(volume, names.data(), static_cast<DWORD>(names.size()), &needed);
			}
			if(names[0]) {
				drive.path = Text::fromT(names.data());
				drive.mounted = true;
			}
			result.push_back(std::move(drive));
		} while(FindNextVolumeW(handle, volume, MAX_PATH));
		FindVolumeClose(handle);
	}
	if(modeSet) SetThreadErrorMode(oldMode, nullptr);
	std::stable_sort(result.begin(), result.end(), [](const Drive& a, const Drive& b) {
		return Util::stricmp(a.path, b.path) < 0;
	});
	return result;
}

string compilerName() {
#ifdef __MINGW64_VERSION_MAJOR
	return string("MinGW-w64 GCC ") + __VERSION__;
#elif defined(__GNUC__)
	return string("GCC ") + __VERSION__;
#elif defined(_MSC_VER)
	return "MSVC " + Util::toString(_MSC_VER) + " (" + Util::toString(_MSC_FULL_VER) + ")";
#else
	return "Unknown";
#endif
}

string buildNumber() {
	// buildLabel is "[Build: 312]".
	const auto first = buildLabel.find_first_of("0123456789");
	if(first == string::npos) return buildLabel;
	return buildLabel.substr(first, buildLabel.find_first_not_of("0123456789", first) - first);
}

// When the program file was last written, in the format of __DATE__ __TIME__ ("Dec  1 2026 17:02:38"), because
// a compile-time stamp would only change when this one file did.
string builtTime() {
	wchar_t path[MAX_PATH * 2] {};
	if(!GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)))) return "Unknown";
	WIN32_FILE_ATTRIBUTE_DATA data {};
	FILETIME local {};
	SYSTEMTIME time {};
	if(!GetFileAttributesExW(path, GetFileExInfoStandard, &data) || !FileTimeToLocalFileTime(&data.ftLastWriteTime, &local) ||
		!FileTimeToSystemTime(&local, &time) || time.wMonth < 1 || time.wMonth > 12) return "Unknown";
	static const char* const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
	char text[40];
	snprintf(text, sizeof(text), "%s %2u %u %02u:%02u:%02u", months[time.wMonth - 1], unsigned(time.wDay), unsigned(time.wYear),
		unsigned(time.wHour), unsigned(time.wMinute), unsigned(time.wSecond));
	return text;
}

uint64_t fileTime(const FILETIME& value) {
	return (static_cast<uint64_t>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
}

string clientUptime() {
	FILETIME created {}, exited {}, kernel {}, user {}, now {};
	GetSystemTimeAsFileTime(&now);
	if(GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) && fileTime(now) >= fileTime(created))
		return formatDuration((fileTime(now) - fileTime(created)) / 10000000);
	return "Unknown";
}

void addClient(Values& v) {
	v.set("app", FULL_APPNAME);
	v.set("version", VERSIONSTRING);
	v.set("version.full", string(VERSIONSTRING) + " " + buildLabel);
	v.set("build", buildNumber());
	v.set("compiler", compilerName());
	v.set("built", builtTime());
	v.set("uptime.client", clientUptime());
	v.set("uptime.system", formatDuration(GetTickCount64() / 1000));
}

void addSystem(Values& v) {
	v.set("os", windowsVersion());
	const auto cpu = cpuInfo();
	v.set("cpu", cpu.name);
	v.set("clock", cpu.clock);
	v.set("cores", cpu.cores ? std::to_string(cpu.cores) : "Unknown");
	v.set("threads", std::to_string(cpu.threads));

	MEMORYSTATUSEX memory {};
	memory.dwLength = sizeof(memory);
	if(GlobalMemoryStatusEx(&memory)) {
		v.set("ram.free", bytes(memory.ullAvailPhys));
		v.set("ram.total", bytes(memory.ullTotalPhys));
		v.set("ram.used", std::to_string(memory.dwMemoryLoad));
		v.set("ram.usedbytes", bytes(memory.ullTotalPhys - memory.ullAvailPhys));
	} else {
		for(const char* name: { "ram.free", "ram.total", "ram.used", "ram.usedbytes" }) v.set(name, "Unknown");
	}

	v.set("resolution", number(GetSystemMetrics(SM_CXSCREEN)) + "x" + number(GetSystemMetrics(SM_CYSCREEN)));
	v.declareGroup("gpu");
	for(const auto& gpu: gpuInfo()) {
		auto& row = v.addRow("gpu");
		row["name"] = gpu.name;
		row["vram"] = gpu.memory;
	}
}

void addStorage(Values& v) {
	const auto drives = localDrives();
	uint64_t storageFree = 0, storageTotal = 0, listedFree = 0, listedTotal = 0, listed = 0;
	v.declareGroup("drive");
	for(const auto& drive: drives) {
		if(!drive.removable) {
			storageFree += drive.free;
			storageTotal += drive.total;
		}
		if(!drive.mounted) continue;
		listedFree += drive.free;
		listedTotal += drive.total;
		++listed;
		auto& row = v.addRow("drive");
		row["path"] = drive.path;
		row["free"] = bytes(drive.free);
		row["total"] = bytes(drive.total);
		row["type"] = drive.removable ? "Removable" : "Fixed";
		row["note"] = drive.removable ? " (removable)" : "";
	}
	v.set("storage.free", bytes(storageFree));
	v.set("storage.total", bytes(storageTotal));
	v.set("drives.free", bytes(listedFree));
	v.set("drives.total", bytes(listedTotal));
	v.set("drives.count", number(listed));
}

void addLibraries(Values& v) {
	v.set("lib.zlib", tidy(zlibVersion()));
	v.set("lib.bzip2", tidy(BZ2_bzlibVersion()));
	v.set("lib.openssl", string(OPENSSL_FULL_VERSION_STR) + " - " + OPENSSL_RELEASE_DATE);
	v.set("lib.miniupnpc", MINIUPNPC_VERSION);
	const auto geoip = MMDB_lib_version();
	v.set("lib.geoip", geoip && *geoip ? geoip : "Bundled");
	v.set("lib.sqlite", SQLiteDB::getLibraryVersion());
	v.set("lib.zstd", ZSTD_versionString());
}

void addNetwork(Values& v) {
	const auto up = SETTING(TOTAL_UPLOAD), down = SETTING(TOTAL_DOWNLOAD);
	v.set("net.session_up", bytes(Socket::getTotalUp()));
	v.set("net.total_up", bytes(up));
	v.set("net.session_down", bytes(Socket::getTotalDown()));
	v.set("net.total_down", bytes(down));
	// A new installation has nothing downloaded to divide by.
	v.set("net.ratio", down > 0 ? Util::toString(double(up) / double(down)) : "N/A");

	const auto uploads = UploadManager::getInstance();
	v.set("net.uploads", uploads ? number(uploads->getUploadCount()) : "0");
	v.set("net.up_speed", uploads ? bytes(std::max<int64_t>(0, uploads->getRunningAverage())) : bytes(0));
	const auto downloads = DownloadManager::getInstance();
	v.set("net.downloads", downloads ? number(downloads->getDownloadCount()) : "0");
	v.set("net.down_speed", downloads ? bytes(std::max<int64_t>(0, downloads->getRunningAverage())) : bytes(0));
}

} // namespace

std::string windowsEditionName(const std::string& editionId, unsigned build) {
	struct Edition {
		const char* id;
		const char* name;
		bool longTerm; // a long-term servicing edition: LTSB before Windows 10 1809, LTSC since
	};
	static const Edition editions[] = {
		{ "Core", "Home", false }, { "CoreN", "Home N", false }, { "CoreSingleLanguage", "Home Single Language", false },
		{ "CoreCountrySpecific", "Home China", false },
		{ "Professional", "Pro", false }, { "ProfessionalN", "Pro N", false },
		{ "ProfessionalWorkstation", "Pro for Workstations", false }, { "ProfessionalWorkstationN", "Pro N for Workstations", false },
		{ "ProfessionalEducation", "Pro Education", false }, { "ProfessionalEducationN", "Pro Education N", false },
		{ "Education", "Education", false }, { "EducationN", "Education N", false },
		{ "Enterprise", "Enterprise", false }, { "EnterpriseN", "Enterprise N", false },
		{ "EnterpriseG", "Enterprise G", false }, { "EnterpriseGN", "Enterprise G N", false },
		{ "EnterpriseS", "Enterprise", true }, { "EnterpriseSN", "Enterprise N", true },
		{ "IoTEnterprise", "IoT Enterprise", false }, { "IoTEnterpriseK", "IoT Enterprise Subscription", false },
		{ "IoTEnterpriseS", "IoT Enterprise", true }, { "IoTEnterpriseSK", "IoT Enterprise Subscription", true },
		{ "CloudEdition", "SE", false }, { "CloudEditionN", "SE N", false }, { "Cloud", "S", false },
		{ "ServerStandard", "Standard", false }, { "ServerDatacenter", "Datacenter", false },
		{ "ServerStandardCore", "Standard (Server Core)", false }, { "ServerDatacenterCore", "Datacenter (Server Core)", false },
		{ "ServerAzureStackHCICor", "Azure Stack HCI", false }
	};
	for(const auto& edition: editions) {
		if(Util::stricmp(editionId, string(edition.id)) != 0) continue;
		string name = edition.name;
		if(edition.longTerm) {
			// The release a long-term servicing build belongs to, where it is one that is known.
			switch(build) {
			case 10240: name += " LTSB 2015"; break;
			case 14393: name += " LTSB 2016"; break;
			case 17763: name += " LTSC 2019"; break;
			case 19044: name += " LTSC 2021"; break;
			case 26100: name += " LTSC 2024"; break;
			default: name += " LTSC"; break;
			}
		}
		return name;
	}
	return editionId;
}

std::string formatDuration(uint64_t seconds, size_t levels) {
	static const struct { uint64_t length; const char* name; } units[] = {
		{ 60 * 60 * 24 * 7, "week" }, { 60 * 60 * 24, "day" }, { 60 * 60, "hour" }, { 60, "minute" }, { 1, "second" }
	};
	string result;
	for(const auto& unit: units) {
		const auto count = seconds / unit.length;
		if(!count) continue;
		if(!result.empty()) result += ' ';
		result += std::to_string(count) + ' ' + unit.name;
		if(count != 1) result += 's';
		if(--levels == 0) return result;
		seconds %= unit.length;
	}
	return result.empty() ? "0 seconds" : result;
}

void openTemplateFile() {
	const auto path = dcpp::StatsTemplate::filePath();
	if(dcpp::File::getSize(path) < 0) dcpp::StatsTemplate::writeDefaultFile(path, false);
	ShellActions::openFile(Text::toT(path));
}

void resetTemplates() {
	dcpp::StatsTemplate::writeDefaultFile(dcpp::StatsTemplate::filePath(), true);
}

dcpp::StatsTemplate::Values collect() {
	Values v;
	addClient(v);
	addSystem(v);
	addStorage(v);
	addLibraries(v);
	addNetwork(v);
	return v;
}

dcpp::StatsTemplate::Result report(const std::string& name, bool rich) {
	string warning;
	const auto file = dcpp::StatsTemplate::loadFile(dcpp::StatsTemplate::filePath(), warning);
	auto result = dcpp::StatsTemplate::render(file, name, rich, collect());
	if(!warning.empty()) result.warning = warning + (result.warning.empty() ? string() : "\n" + result.warning);
	return result;
}

}
