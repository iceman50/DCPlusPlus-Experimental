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

#ifndef DCPLUSPLUS_DCPP_WEB_ACCESS_H
#define DCPLUSPLUS_DCPP_WEB_ACCESS_H

#include <cstdint>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

/** What a web user may do. The names (see accessToString) are the ones the web API and the stock web UI use. */
enum class Access : int8_t {
	/** A permission nothing grants: for handlers that are refused for everyone. */
	NONE = -2,
	/** No permission needed. */
	ANY = -1,
	/** Everything. */
	ADMIN = 0,

	SEARCH,
	DOWNLOAD,
	TRANSFERS,

	EVENTS_VIEW,
	EVENTS_EDIT,

	QUEUE_VIEW,
	QUEUE_EDIT,

	FAVORITE_HUBS_VIEW,
	FAVORITE_HUBS_EDIT,

	SETTINGS_VIEW,
	SETTINGS_EDIT,

	SHARE_VIEW,
	SHARE_EDIT,

	FILESYSTEM_VIEW,
	FILESYSTEM_EDIT,

	HUBS_VIEW,
	HUBS_EDIT,
	HUBS_SEND,

	PRIVATE_CHAT_VIEW,
	PRIVATE_CHAT_EDIT,
	PRIVATE_CHAT_SEND,

	FILELISTS_VIEW,
	FILELISTS_EDIT,

	VIEW_FILES_VIEW,
	VIEW_FILES_EDIT,

	LAST
};

/** The API's name of a permission. Only for ADMIN and above. */
const std::string& accessToString(Access access) noexcept;

/** The permission with this name, or Access::LAST when there is none. */
Access stringToAccess(const std::string& name) noexcept;

typedef std::vector<Access> AccessList;

}
}

#endif
