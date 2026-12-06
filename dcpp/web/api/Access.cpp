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
#include <dcpp/web/api/Access.h>

#include <algorithm>

namespace dcpp {
namespace web {

namespace {

// In the order of the enum, from ADMIN. The two view-file names are singular, as in the API.
const std::vector<std::string>& names() {
	static const std::vector<std::string> n = {
		"admin",

		"search",
		"download",
		"transfers",

		"events_view",
		"events_edit",

		"queue_view",
		"queue_edit",

		"favorite_hubs_view",
		"favorite_hubs_edit",

		"settings_view",
		"settings_edit",

		"share_view",
		"share_edit",

		"filesystem_view",
		"filesystem_edit",

		"hubs_view",
		"hubs_edit",
		"hubs_send",

		"private_chat_view",
		"private_chat_edit",
		"private_chat_send",

		"filelists_view",
		"filelists_edit",

		"view_file_view",
		"view_file_edit",
	};
	return n;
}

}

const std::string& accessToString(Access access) noexcept {
	static const std::string none;
	const auto i = static_cast<int>(access);
	if(i < 0 || i >= static_cast<int>(names().size())) {
		return none;
	}
	return names()[static_cast<size_t>(i)];
}

Access stringToAccess(const std::string& name) noexcept {
	const auto& n = names();
	auto p = std::find(n.begin(), n.end(), name);
	return p == n.end() ? Access::LAST : static_cast<Access>(p - n.begin());
}

}
}
