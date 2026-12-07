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

private:
	int handleGetDiskInfo(ApiRequest& request);
	int handleListItems(ApiRequest& request);
	int handlePostDirectory(ApiRequest& request);
};

}
}

#endif
