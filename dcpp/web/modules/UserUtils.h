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

#ifndef DCPLUSPLUS_DCPP_WEB_USER_UTILS_H
#define DCPLUSPLUS_DCPP_WEB_USER_UTILS_H

#include <dcpp/forward.h>
#include <dcpp/web/api/Json.h>

#include <set>
#include <string>

namespace dcpp {
namespace web {

/** Users (not the ones in one hub, but a person who may be in several or none) as the API shows them. */
struct UserUtils {
	/** The flags every user has: "self", "bot", "favorite", "nmdc", "offline", ... */
	static std::set<std::string> getUserFlags(const UserPtr& user);
	/** Adds what one hub says of the user ("away", "op", "hidden", "passive", "bot"). */
	static void appendIdentityFlags(const Identity& identity, std::set<std::string>& flags);

	/** { id, cid, nicks, hub_names, hub_urls, flags } */
	static json serializeUser(const UserPtr& user);
	/** A user as met in a hub: { cid, nicks, hub_url, hub_names, hub_urls, flags } */
	static json serializeHintedUser(const UserPtr& user, const std::string& hubUrl);
	/** The user a request names: { cid, hub_url }. */
	struct UserInput {
		UserPtr user;
		std::string hubUrl;
	};
	/** Read the user in the field of the body.
	 * @throws JsonException for a missing or malformed value, RequestException (404) for a user the client doesn't know */
	static UserInput readUser(const json& body, const std::string& field = "user");
	/** The items of a list as one text, separated by commas. */
	static std::string joinList(const std::vector<std::string>& list);
};

}
}

#endif
