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

#ifndef DCPLUSPLUS_DCPP_WEB_FILESYSTEM_API_H
#define DCPLUSPLUS_DCPP_WEB_FILESYSTEM_API_H

#include <dcpp/web/api/ApiModule.h>

namespace dcpp {
namespace web {

/** "filesystem": looking around the disks of the machine the client runs on (for choosing folders). */
class FilesystemApi : public ApiModule {
public:
	explicit FilesystemApi(Session* session);
	~FilesystemApi() override;

	/**
	 * A path on another computer. Looking at one makes Windows sign in there, so calls that every account
	 * may use don't look unless the account may view the file system anyway.
	 */
	static bool isNetworkPath(const std::string& path) noexcept {
		const auto separator = [](char c) { return c == '/' || c == '\\'; };
		return path.size() >= 2 && separator(path[0]) && separator(path[1]);
	}

private:
	int handleGetDiskInfo(ApiRequest& request);
	int handleListItems(ApiRequest& request);
	int handlePostDirectory(ApiRequest& request);
};

}
}

#endif
