/*
 * Copyright (C) 2026 iceman50
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "stdinc.h"
#include <dcpp/web/modules/FilesystemApi.h>

#include <dcpp/core/io/File.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/FileTypeUtils.h>

#include <algorithm>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/statvfs.h>
#endif

namespace dcpp {
namespace web {

namespace {

/** The path with a separator at its end; the web interface may send either form. */
std::string withSeparator(std::string path) {
	if(!path.empty() && path.back() != PATH_SEPARATOR && path.back() != '/') {
		path += PATH_SEPARATOR;
	}
	return path;
}

bool freeAndTotalSpace(const std::string& path, int64_t& freeSpace, int64_t& totalSpace) {
	// A folder that doesn't exist (yet) is on the same disk as the closest folder that does.
	auto probe = path;
	for(int i = 0; i < 64; ++i) {
#ifdef _WIN32
		ULARGE_INTEGER available, total, free;
		if(::GetDiskFreeSpaceExW(File::toNativePath(probe.empty() ? "." : probe).c_str(), &available, &total, &free)) {
			freeSpace = static_cast<int64_t>(available.QuadPart);
			totalSpace = static_cast<int64_t>(total.QuadPart);
			return true;
		}
#else
		struct statvfs info;
		if(::statvfs(probe.empty() ? "." : probe.c_str(), &info) == 0) {
			freeSpace = static_cast<int64_t>(info.f_bavail) * static_cast<int64_t>(info.f_frsize);
			totalSpace = static_cast<int64_t>(info.f_blocks) * static_cast<int64_t>(info.f_frsize);
			return true;
		}
#endif

		auto trimmed = probe;
		while(!trimmed.empty() && (trimmed.back() == PATH_SEPARATOR || trimmed.back() == '/')) {
			trimmed.pop_back();
		}
		const auto slash = trimmed.find_last_of("/\\");
		if(slash == std::string::npos || slash == 0) {
			break;
		}
		probe = trimmed.substr(0, slash + 1);
	}
	return false;
}

json listDrives() {
	auto list = json::array();
#ifdef _WIN32
	wchar_t buffer[512];
	const auto length = ::GetLogicalDriveStringsW(static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0])) - 1, buffer);
	for(DWORD i = 0; i < length && i < sizeof(buffer) / sizeof(buffer[0]);) {
		std::wstring drive(buffer + i);
		if(drive.empty()) {
			break;
		}
		i += static_cast<DWORD>(drive.size()) + 1;
		list.push_back({ { "name", Text::wideToUtf8(drive) }, { "type", FileTypeUtils::serializeFolderType() } });
	}
#endif
	return list;
}

json listDirectory(const std::string& path, bool directoriesOnly) {
	auto list = json::array();
	for(FileFindIter i(withSeparator(path) + "*"), end; i != end; ++i) {
		const auto name = i->getFileName();
		if(name == "." || name == "..") {
			continue;
		}

		const bool directory = i->isDirectory();
		if(directoriesOnly && !directory) {
			continue;
		}

		json item = { { "name", name } };
		if(directory) {
			item["type"] = FileTypeUtils::serializeFolderType();
		} else {
			item["type"] = FileTypeUtils::serializeFileType(name);
			item["size"] = i->getSize();
		}
		list.push_back(std::move(item));
	}
	return list;
}

}

FilesystemApi::FilesystemApi(Session* s) : ApiModule(s) {
	handler(Access::ANY, METHOD_POST, { Param::exact("disk_info") }, &FilesystemApi::handleGetDiskInfo);
	handler(Access::FILESYSTEM_VIEW, METHOD_POST, { Param::exact("list_items") }, &FilesystemApi::handleListItems);
	handler(Access::FILESYSTEM_EDIT, METHOD_POST, { Param::exact("directory") }, &FilesystemApi::handlePostDirectory);
}

FilesystemApi::~FilesystemApi() { }

int FilesystemApi::handleListItems(ApiRequest& request) {
	const auto& body = request.getRequestBody();
#ifdef _WIN32
	const bool allowEmpty = true;
#else
	const bool allowEmpty = false;
#endif

	// Reading a folder can take a while.
	const auto path = JsonUtil::getField<std::string>("path", body, allowEmpty);
	const auto directoriesOnly = JsonUtil::getOptionalFieldDefault<bool>("directories_only", body, false);
	auto complete = request.defer();
	addAsyncTask([path, directoriesOnly, complete] {
		if(path.empty()) {
			complete(status::ok, listDrives(), json());
			return;
		}

		if(!File::isDirectory(path)) {
			complete(status::bad_request, json(), ApiRequest::toResponseErrorStr("Directory " + path + " doesn't exist"));
			return;
		}

		try {
			complete(status::ok, listDirectory(path, directoriesOnly), json());
		} catch(const std::exception& e) {
			complete(status::internal_server_error, json(), ApiRequest::toResponseErrorStr(std::string("Failed to get directory content: ") + e.what()));
		}
	});

	return status::deferred;
}

int FilesystemApi::handlePostDirectory(ApiRequest& request) {
	const auto path = withSeparator(JsonUtil::getField<std::string>("path", request.getRequestBody(), false));
	if(!File::isAbsolute(path)) {
		JsonUtil::throwError("path", JsonException::ERROR_INVALID, "The path must be absolute");
	}

	if(File::isDirectory(path)) {
		request.setResponseErrorStr("Directory exists");
		return status::bad_request;
	}

	try {
		File::ensureDirectory(path);
	} catch(const std::exception& e) {
		request.setResponseErrorStr(std::string("Failed to create directory: ") + e.what());
		return status::internal_server_error;
	}

	if(!File::isDirectory(path)) {
		request.setResponseErrorStr("Failed to create directory");
		return status::internal_server_error;
	}

	return status::no_content;
}

int FilesystemApi::handleGetDiskInfo(ApiRequest& request) {
	const auto paths = JsonUtil::getField<std::vector<std::string>>("paths", request.getRequestBody(), false);

	const bool mayBrowse = request.getSession()->getUser()->hasPermission(Access::FILESYSTEM_VIEW);

	auto list = json::array();
	for(const auto& path: paths) {
		int64_t freeSpace = 0, totalSpace = 0;
		if(mayBrowse || !isNetworkPath(path)) {
			freeAndTotalSpace(path, freeSpace, totalSpace);
		}
		list.push_back({ { "path", path }, { "free_space", freeSpace }, { "total_space", totalSpace } });
	}

	request.setResponseBody(list);
	return status::ok;
}

}
}
