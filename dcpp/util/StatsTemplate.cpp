/*
 * Copyright (C) 2026 iceman50
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "stdinc.h"
#include <dcpp/util/StatsTemplate.h>

#include <dcpp/core/io/File.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>

#include <algorithm>
#include <cctype>

namespace dcpp {

namespace {

// The plain templates reproduce the BDC++ reports line for line: "\t" separates a label from its
// value, a leading "\n" is the line break that starts a report on a line of its own, and a trailing
// "\n" is the one that ends it.
const char* const statsPlain = R"TPL(\n_[ %[app] %[version] Client Information ]_
 |
 | Uptime
 |\tCLI\t%[uptime.client]
 |\tSYS\t%[uptime.system]
 |
 | Client
 |\tAPP\t%[app]
 |\tVER\t%[version]
 |\tCMP\t%[compiler]
 |\tDOB\t%[built]
 |
 | System
 |\tOS\t%[os]
 |\tCPU\t%[cpu]
 |\tCLK\t%[clock]
 |\tTHD\t%[threads]
 |\tRAM\t%[ram.free] / %[ram.total] (%[ram.used]% used)
 |\tSTR\t%[storage.free]/%[storage.total] (free/total)
 |\tGFX\t%[gpu.name]
 |\tRES\t%[resolution]
 |
 | Libs
 |\tZLib version: %[lib.zlib]
 |\tBZip2 version: %[lib.bzip2]
 |\tOpenSSL version: %[lib.openssl]
 |\tMiniUPnPc version: %[lib.miniupnpc]
 |\tGeoIP2 version: %[lib.geoip]
 |\tSQLite version: %[lib.sqlite]
 |\tZstandard version: %[lib.zstd]\n)TPL";

const char* const netstatPlain = R"TPL(\n_[ %[app] %[version] Network Statistics ]_
 |
 | Uploads
 |\tSUL\t%[net.session_up]
 |\tTUL\t%[net.total_up]
 |\tRUL\t%[net.uploads] Running Upload(s)
 |\tULS\t%[net.up_speed]/s
 |
 | Downloads
 |\tSDL\t%[net.session_down]
 |\tTDL\t%[net.total_down]
 |\tRDL\t%[net.downloads] Running Download(s)
 |\tDLS\t%[net.down_speed]/s
 |
 | Ratio\t%[net.ratio]\n)TPL";

const char* const diskinfoPlain = R"TPL(\n\n_[ %[app] %[version] Drive Statistics ]_
 |\t Mount path: %[drive.path]  \tDrive space (free/total) %[drive.free]/%[drive.total]%[drive.note]
 |\t\s
 | \t Total drive space (free/total): %[drives.free] / %[drives.total]
 |\t Total drive count: %[drives.count]\n)TPL";

const char* const diskfreePlain = R"TPL(%[storage.free]/%[storage.total])TPL";

const char* const uptimePlain = R"TPL(\n | %[app] %[version] Uptime
 |\tCLI\t%[uptime.client]
 |\tSYS\t%[uptime.system])TPL";

const char* const osinfoPlain = R"TPL(\n | System
 |\tOS\t%[os]
 |\tCPU\t%[cpu]
 |\tCLK\t%[clock]
 |\tTHD\t%[threads]
 |\tRAM\t%[ram.free] / %[ram.total] (%[ram.used]% used)
 |\tSTR\t%[storage.free]/%[storage.total] (free/total)
 |\tGFX\t%[gpu.name]
 |\tRES\t%[resolution])TPL";

const char* const cinfoPlain = R"TPL(\n | Client
 |\tAPP\t%[app]
 |\tVER\t%[version]
 |\tCMP\t%[compiler]
 |\tDOB\t%[built])TPL";

const char* const libsPlain = R"TPL(\n | Libs
 |\tZLib version: %[lib.zlib]
 |\tBZip2 version: %[lib.bzip2]
 |\tOpenSSL version: %[lib.openssl]
 |\tMiniUPnPc version: %[lib.miniupnpc]
 |\tGeoIP2 version: %[lib.geoip]
 |\tSQLite version: %[lib.sqlite]
 |\tZstandard version: %[lib.zstd])TPL";

// The rich templates are Markdown (RTF0 is CommonMark with tables), so they need a header row for
// every table and at least some formatting to be sent as rich text.
const char* const statsRich = R"TPL(### %[app] %[version] - Client Information

| Uptime | |
|:--|:--|
| Client | %[uptime.client] |
| System | %[uptime.system] |

| Client | |
|:--|:--|
| Application | %[app] |
| Version | %[version] |
| Compiler | %[compiler] |
| Built | %[built] |

| System | |
|:--|:--|
| OS | %[os] |
| CPU | %[cpu] |
| Clock | %[clock] |
| Threads | %[threads] |
| RAM | %[ram.free] free of %[ram.total] (%[ram.used]% used) |
| Storage | %[storage.free] free of %[storage.total] |
| Graphics | %[gpu.name] |
| Screen | %[resolution] |

| Libraries | |
|:--|:--|
| ZLib | %[lib.zlib] |
| BZip2 | %[lib.bzip2] |
| OpenSSL | %[lib.openssl] |
| MiniUPnPc | %[lib.miniupnpc] |
| GeoIP2 | %[lib.geoip] |
| SQLite | %[lib.sqlite] |
| Zstandard | %[lib.zstd] |)TPL";

const char* const netstatRich = R"TPL(### %[app] %[version] - Network Statistics

| Uploads | |
|:--|:--|
| This session | %[net.session_up] |
| Total | %[net.total_up] |
| Running | %[net.uploads] |
| Speed | %[net.up_speed]/s |

| Downloads | |
|:--|:--|
| This session | %[net.session_down] |
| Total | %[net.total_down] |
| Running | %[net.downloads] |
| Speed | %[net.down_speed]/s |

Ratio: **%[net.ratio]**)TPL";

const char* const diskinfoRich = R"TPL(### %[app] %[version] - Drive Statistics

| Drive | Free | Total |
|:--|--:|--:|
| %[drive.path]%[drive.note] | %[drive.free] | %[drive.total] |
| **All drives** | **%[drives.free]** | **%[drives.total]** |

%[drives.count] drive(s))TPL";

const char* const diskfreeRich = R"TPL(**Drive space** (free/total): %[storage.free] / %[storage.total])TPL";

const char* const uptimeRich = R"TPL(**%[app] %[version]** uptime: client %[uptime.client], system %[uptime.system])TPL";

const char* const osinfoRich = R"TPL(| System | |
|:--|:--|
| OS | %[os] |
| CPU | %[cpu] |
| Clock | %[clock] |
| Threads | %[threads] |
| RAM | %[ram.free] free of %[ram.total] (%[ram.used]% used) |
| Storage | %[storage.free] free of %[storage.total] |
| Graphics | %[gpu.name] |
| Screen | %[resolution] |)TPL";

const char* const cinfoRich = R"TPL(| Client | |
|:--|:--|
| Application | %[app] |
| Version | %[version] |
| Compiler | %[compiler] |
| Built | %[built] |)TPL";

const char* const libsRich = R"TPL(| Libraries | |
|:--|:--|
| ZLib | %[lib.zlib] |
| BZip2 | %[lib.bzip2] |
| OpenSSL | %[lib.openssl] |
| MiniUPnPc | %[lib.miniupnpc] |
| GeoIP2 | %[lib.geoip] |
| SQLite | %[lib.sqlite] |
| Zstandard | %[lib.zstd] |)TPL";

struct Builtin {
	const char* section;
	const char* text;
};

const Builtin builtins[] = {
	{ "stats", statsPlain }, { "stats-rich", statsRich },
	{ "netstat", netstatPlain }, { "netstat-rich", netstatRich },
	{ "diskinfo", diskinfoPlain }, { "diskinfo-rich", diskinfoRich },
	{ "diskfree", diskfreePlain }, { "diskfree-rich", diskfreeRich },
	{ "uptime", uptimePlain }, { "uptime-rich", uptimeRich },
	{ "osinfo", osinfoPlain }, { "osinfo-rich", osinfoRich },
	{ "cinfo", cinfoPlain }, { "cinfo-rich", cinfoRich },
	{ "libs", libsPlain }, { "libs-rich", libsRich }
};

string lower(string s) {
	for(auto& c: s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

bool isNameChar(char c) {
	return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.';
}

vector<string> splitLines(const string& text) {
	vector<string> lines;
	size_t start = 0;
	while(start <= text.size()) {
		auto end = text.find('\n', start);
		if(end == string::npos) end = text.size();
		auto line = text.substr(start, end - start);
		if(!line.empty() && line.back() == '\r') line.pop_back();
		lines.push_back(std::move(line));
		if(end == text.size()) break;
		start = end + 1;
	}
	return lines;
}

bool isBlank(const string& line) {
	return line.find_first_not_of(" \t") == string::npos;
}

// A header is a known section name in brackets on a line of its own.
bool headerName(const string& line, string& name) {
	auto trimmed = line;
	while(!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) trimmed.pop_back();
	if(trimmed.size() <= 2 || trimmed.front() != '[' || trimmed.back() != ']') return false;
	const auto candidate = lower(trimmed.substr(1, trimmed.size() - 2));
	for(const auto& builtin: builtins) {
		if(candidate == builtin.section) {
			name = candidate;
			return true;
		}
	}
	return false;
}

string unescape(const string& line) {
	string result;
	result.reserve(line.size());
	for(size_t i = 0; i < line.size(); ++i) {
		if(line[i] == '\\' && i + 1 < line.size()) {
			switch(line[i + 1]) {
			case 't': result += '\t'; ++i; continue;
			case 'n': result += '\n'; ++i; continue;
			case 's': result += ' '; ++i; continue;
			case '\\': result += '\\'; ++i; continue;
			default: break; // not ours (Markdown has its own escapes): keep the backslash
			}
		}
		result += line[i];
	}
	return result;
}

// A value never carries control characters into a message, and in Markdown it cannot become formatting
// (or break a table cell).
string cleanValue(const string& value, bool markdown) {
	string result;
	result.reserve(value.size());
	for(const char c: value) {
		const auto u = static_cast<unsigned char>(c);
		if(u < 0x20 || u == 0x7f) {
			result += ' ';
			continue;
		}
		if(markdown && (c == '\\' || c == '*' || c == '_' || c == '[' || c == ']' || c == '<' || c == '>' ||
			c == '|' || c == '~' || c == '`')) result += '\\';
		result += c;
	}
	return result;
}

// The name of a "%[name]" starting at pos, or an empty string; `end` is the position after the "]".
string tokenAt(const string& line, size_t pos, size_t& end) {
	if(line.compare(pos, 2, "%[") != 0) return string();
	const auto close = line.find(']', pos + 2);
	if(close == string::npos || close == pos + 2 || close - (pos + 2) > 64) return string();
	for(auto i = pos + 2; i < close; ++i) {
		if(!isNameChar(line[i])) return string();
	}
	end = close + 1;
	return lower(line.substr(pos + 2, close - pos - 2));
}

// The repeating group a line belongs to: the group of the first "group.name" value it uses.
string lineGroup(const string& line, const StatsTemplate::Values& values) {
	for(size_t pos = line.find("%["); pos != string::npos; pos = line.find("%[", pos + 1)) {
		size_t end = 0;
		const auto name = tokenAt(line, pos, end);
		const auto dot = name.find('.');
		if(!name.empty() && dot != string::npos && values.groups.count(name.substr(0, dot))) return name.substr(0, dot);
	}
	return string();
}

string substitute(const string& line, const StatsTemplate::Values& values, const string& group,
	const StatsTemplate::Row* row, bool markdown)
{
	string result;
	size_t pos = 0;
	while(pos < line.size()) {
		size_t end = 0;
		const auto name = line[pos] == '%' ? tokenAt(line, pos, end) : string();
		if(name.empty()) {
			result += line[pos++];
			continue;
		}
		const auto dot = name.find('.');
		const auto prefix = dot == string::npos ? string() : name.substr(0, dot);
		if(!prefix.empty() && values.groups.count(prefix)) {
			if(prefix == group && row) {
				const auto found = row->find(name.substr(dot + 1));
				result += found == row->end() ? line.substr(pos, end - pos) : cleanValue(found->second, markdown);
			}
			// A value of another group has no row on this line.
		} else {
			const auto found = values.single.find(name);
			result += found == values.single.end() ? line.substr(pos, end - pos) : cleanValue(found->second, markdown);
		}
		pos = end;
	}
	return result;
}

} // namespace

const vector<StatsTemplate::Report>& StatsTemplate::reports() {
	static const vector<Report> list = {
		{ "stats", "System and client information (also /sysinfo, /si)" },
		{ "netstat", "Upload and download statistics (/netstat, /ns)" },
		{ "diskinfo", "Every drive with its free and total space (/diskinfo, /di)" },
		{ "diskfree", "Free and total space of the system's drives (/diskfree, /df)" },
		{ "uptime", "Client and system uptime (/uptime, /ut)" },
		{ "osinfo", "Windows and hardware (/osinfo, /os)" },
		{ "cinfo", "Client version and build (/cinfo, /ci)" },
		{ "libs", "Versions of the libraries in use (/libs)" }
	};
	return list;
}

const vector<StatsTemplate::Token>& StatsTemplate::tokens() {
	static const vector<Token> list = {
		{ "app", "program name, such as DC++ Experimental" },
		{ "version", "version, such as 0.8842-RC4" },
		{ "version.full", "version with the build number" },
		{ "build", "build number" },
		{ "compiler", "compiler used to build the program" },
		{ "built", "when the program file was built" },
		{ "uptime.client", "how long the program has been running" },
		{ "uptime.system", "how long Windows has been running" },
		{ "os", "Windows version, edition and bitness" },
		{ "cpu", "processor name" },
		{ "clock", "processor speed" },
		{ "cores", "physical processor cores" },
		{ "threads", "logical processors" },
		{ "ram.free", "available memory" },
		{ "ram.total", "installed memory" },
		{ "ram.used", "percentage of memory in use" },
		{ "ram.usedbytes", "memory in use" },
		{ "storage.free", "free space on the fixed drives" },
		{ "storage.total", "size of the fixed drives" },
		{ "resolution", "primary screen size" },
		{ "gpu.name", "graphics adapter (repeats for each adapter)" },
		{ "gpu.vram", "dedicated video memory (repeats for each adapter)" },
		{ "lib.zlib", "zlib version" },
		{ "lib.bzip2", "bzip2 version" },
		{ "lib.openssl", "OpenSSL version and date" },
		{ "lib.miniupnpc", "MiniUPnPc version" },
		{ "lib.geoip", "libmaxminddb (country database) version" },
		{ "lib.sqlite", "SQLite version" },
		{ "lib.zstd", "Zstandard version" },
		{ "net.session_up", "data uploaded since the program started" },
		{ "net.total_up", "data uploaded in total" },
		{ "net.uploads", "running uploads" },
		{ "net.up_speed", "current upload speed" },
		{ "net.session_down", "data downloaded since the program started" },
		{ "net.total_down", "data downloaded in total" },
		{ "net.downloads", "running downloads" },
		{ "net.down_speed", "current download speed" },
		{ "net.ratio", "total uploaded divided by total downloaded" },
		{ "drive.path", "drive or mount point (repeats for each drive)" },
		{ "drive.free", "free space (repeats for each drive)" },
		{ "drive.total", "size (repeats for each drive)" },
		{ "drive.type", "Fixed or Removable (repeats for each drive)" },
		{ "drive.note", "\" (removable)\" for a removable drive, else nothing (repeats for each drive)" },
		{ "drives.free", "free space of all listed drives" },
		{ "drives.total", "size of all listed drives" },
		{ "drives.count", "number of listed drives" }
	};
	return list;
}

bool StatsTemplate::isReport(const string& name, string* canonical) {
	const auto key = lower(name);
	for(const auto& report: reports()) {
		if(key == report.section) {
			if(canonical) *canonical = key;
			return true;
		}
	}
	return false;
}

string StatsTemplate::defaultTemplate(const string& section) {
	const auto key = lower(section);
	for(const auto& builtin: builtins) {
		if(key == builtin.section) return builtin.text;
	}
	return string();
}

string StatsTemplate::defaultFile() {
	string text =
		"; Layout of the chat reports: /stats, /netstat, /diskinfo, /diskfree, /uptime, /osinfo, /cinfo and /libs.\n"
		"; Edit this file and the next report uses it. \"/stats reset\" puts the original back (keeping this one as .bak).\n"
		";\n"
		"; Every report has a section for plain chat and one ending in -rich, written in Markdown, for RTF0 chats\n"
		"; (send it with \"/stats rtf\"). Delete a section to use the built-in one again.\n"
		";\n"
		"; In a section:\n"
		";   %[name]   is replaced by a value (the names are listed below); a name that is not known is left as typed\n"
		";   A line with a repeating value (drive.* or gpu.*) is written once for each drive or adapter, and left out if there is none\n"
		";   \\t is a tab, \\s a space (for the end of a line), \\n an extra line break, \\\\ a backslash\n"
		";   Lines starting with ; (like these) are ignored. Blank lines around a section are ignored too.\n"
		";\n"
		"; Names:\n";
	for(const auto& token: tokens()) {
		auto label = "%[" + string(token.name) + "]";
		if(label.size() < 24) label.resize(24, ' ');
		text += ";   " + label + "  " + token.description + "\n";
	}
	text += "\n";
	for(const auto& report: reports()) {
		for(const bool rich: { false, true }) {
			const auto section = sectionName(report.section, rich);
			text += "[" + section + "]\n" + defaultTemplate(section) + "\n\n";
		}
	}
	return text;
}

string StatsTemplate::findSection(const string& fileText, const string& section, bool& found) {
	found = false;
	const auto wanted = lower(section);
	vector<string> body;
	bool inside = false;
	for(const auto& line: splitLines(fileText)) {
		string name;
		if(headerName(line, name)) {
			if(inside) break;
			if(name == wanted && !found) {
				found = true;
				inside = true;
			}
			continue;
		}
		if(inside) body.push_back(line);
	}
	size_t first = 0, last = body.size();
	while(first < last && isBlank(body[first])) ++first;
	while(last > first && isBlank(body[last - 1])) --last;
	string result;
	for(auto i = first; i < last; ++i) {
		if(i > first) result += '\n';
		result += body[i];
	}
	return result;
}

string StatsTemplate::sectionText(const string& fileText, const string& section, bool* custom) {
	bool found = false;
	auto text = fileText.empty() ? string() : findSection(fileText, section, found);
	if(custom) *custom = found;
	return found ? text : defaultTemplate(section);
}

string StatsTemplate::replaceSection(const string& fileText, const string& section, const string& body) {
	const auto wanted = lower(section);
	// A new file is for editing in Windows editors, which are happiest with Windows line breaks.
	const bool crlf = fileText.empty() || fileText.find("\r\n") != string::npos;
	auto lines = splitLines(fileText.empty() ? defaultFile() : fileText);
	while(!lines.empty() && lines.back().empty()) lines.pop_back();

	auto bodyLines = splitLines(body);
	while(!bodyLines.empty() && isBlank(bodyLines.back())) bodyLines.pop_back();
	size_t skip = 0;
	while(skip < bodyLines.size() && isBlank(bodyLines[skip])) ++skip;
	bodyLines.erase(bodyLines.begin(), bodyLines.begin() + skip);

	size_t headerIndex = string::npos, endIndex = lines.size();
	for(size_t i = 0; i < lines.size(); ++i) {
		string name;
		if(!headerName(lines[i], name)) continue;
		if(headerIndex != string::npos) {
			endIndex = i;
			break;
		}
		if(name == wanted) headerIndex = i;
	}

	vector<string> out;
	if(headerIndex == string::npos) {
		out = lines;
		if(!out.empty()) out.push_back(string());
		out.push_back("[" + wanted + "]");
		out.insert(out.end(), bodyLines.begin(), bodyLines.end());
	} else {
		out.assign(lines.begin(), lines.begin() + headerIndex + 1);
		out.insert(out.end(), bodyLines.begin(), bodyLines.end());
		if(endIndex < lines.size()) {
			out.push_back(string());
			out.insert(out.end(), lines.begin() + endIndex, lines.end());
		}
	}
	string result;
	for(const auto& line: out) result += line + (crlf ? "\r\n" : "\n");
	return result;
}

vector<string> StatsTemplate::unknownNames(const string& text) {
	vector<string> names;
	for(size_t pos = text.find("%["); pos != string::npos; pos = text.find("%[", pos + 1)) {
		size_t end = 0;
		const auto name = tokenAt(text, pos, end);
		if(!name.empty() && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
	}
	return names;
}

string StatsTemplate::expand(const string& body, const Values& values, bool markdown) {
	string result;
	bool any = false;
	for(const auto& raw: splitLines(body)) {
		if(!raw.empty() && raw[0] == ';') continue;
		const auto line = unescape(raw);
		const auto group = lineGroup(line, values);
		string text;
		if(group.empty()) {
			text = substitute(line, values, string(), nullptr, markdown);
		} else {
			const auto rows = values.groups.find(group);
			if(rows == values.groups.end() || rows->second.empty()) continue;
			for(size_t i = 0; i < rows->second.size(); ++i) {
				if(i) text += '\n';
				text += substitute(line, values, group, &rows->second[i], markdown);
			}
		}
		if(any) result += '\n';
		result += text;
		any = true;
		if(result.size() > maxOutputSize) {
			// Cut between characters: half of a UTF-8 sequence would make the whole message invalid.
			auto cut = maxOutputSize;
			while(cut > 0 && (static_cast<unsigned char>(result[cut]) & 0xC0) == 0x80) --cut;
			result.resize(cut);
			break;
		}
	}
	return result;
}

StatsTemplate::Result StatsTemplate::render(const string& fileText, const string& report, bool rich, const Values& values) {
	Result result;
	string canonical;
	if(!isReport(report, &canonical)) {
		result.warning = "Unknown report: " + report;
		return result;
	}
	const auto section = sectionName(canonical, rich);
	bool found = false;
	string body;
	if(!fileText.empty()) body = findSection(fileText, section, found);
	if(!found) body = defaultTemplate(section);
	result.text = expand(body, values, rich);
	if(result.text.empty()) {
		result.warning = "The [" + section + "] template produced nothing. Fix it in " + filePath() + ", or use \"/stats reset\".";
		return result;
	}
	result.ok = true;
	return result;
}

string StatsTemplate::filePath() {
	return Util::getPath(Util::PATH_USER_CONFIG) + "StatsTemplates.txt";
}

string StatsTemplate::loadFile(const string& path, string& warning) {
	const auto size = File::getSize(path);
	if(size < 0) return string(); // no file: the built-in templates
	if(static_cast<uint64_t>(size) > maxFileSize) {
		warning = "The template file is larger than " + Util::toString(static_cast<int64_t>(maxFileSize / 1024)) +
			" KiB, so the built-in templates were used.";
		return string();
	}
	string text;
	try {
		text = File(path, File::READ, File::OPEN).read();
	} catch(const Exception& e) {
		warning = "The template file could not be read (" + e.getError() + "), so the built-in templates were used.";
		return string();
	}
	if(text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
	if(!Text::validateUtf8(text)) {
		warning = "The template file is not valid UTF-8, so the built-in templates were used. Save it as UTF-8.";
		return string();
	}
	return text;
}

namespace {

// Writes next to the file and moves it into place, so an interrupted write never leaves half a file. A file that
// is replaced can be kept as ".bak".
void writeTextFile(const string& path, const string& text, bool keepBackup) {
	File::ensureDirectory(path);
	const auto temporary = path + ".tmp";
	try {
		{
			File out(temporary, File::WRITE, File::CREATE | File::TRUNCATE);
			out.write(text);
		}
		if(keepBackup && File::getSize(path) >= 0) {
			File::deleteFile(path + ".bak");
			File::renameFile(path, path + ".bak");
		}
		File::renameFile(temporary, path);
	} catch(...) {
		// Nothing half-written is left beside the file.
		File::deleteFile(temporary);
		throw;
	}
}

}

void StatsTemplate::writeDefaultFile(const string& path, bool keepBackup) {
	string text;
	for(const auto& line: splitLines(defaultFile())) text += line + "\r\n";
	while(text.size() > 4 && text.compare(text.size() - 4, 4, "\r\n\r\n") == 0) text.erase(text.size() - 2);
	writeTextFile(path, text, keepBackup);
}

void StatsTemplate::saveSection(const string& path, const string& section, const string& body) {
	if(!isReport(section.size() > 5 && section.compare(section.size() - 5, 5, "-rich") == 0 ?
		section.substr(0, section.size() - 5) : section))
		throw Exception("Unknown report layout: " + section);
	if(body.size() > maxFileSize / 4) throw Exception("The layout is too large.");
	for(const auto& line: splitLines(body)) {
		string name;
		if(headerName(line, name)) throw Exception("A line of the layout, \"" + line + "\", would start a new section of the file.");
	}
	string warning;
	const auto existing = loadFile(path, warning);
	// An unreadable file is the user's to fix: saving from the built-in layouts would replace it.
	if(!warning.empty()) throw Exception("The layout file can't be used, so nothing was saved. " + warning);
	writeTextFile(path, replaceSection(existing, section, body), false);
}

} // namespace dcpp
