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
#include <dcpp/web/modules/ShareProfileApi.h>

#include <dcpp/share/ShareManager.h>

namespace dcpp {
namespace web {

ShareProfileApi::ShareProfileApi(Session* s) : SubscribableApiModule(s, Access::ANY) {
	// There is only the one profile, so these don't happen; clients may still subscribe.
	createSubscriptions({ "share_profile_added", "share_profile_updated", "share_profile_removed" });

	handler(Access::ANY, METHOD_GET, {}, &ShareProfileApi::handleGetProfiles);
	handler(Access::ANY, METHOD_GET, { Param::number("id_param") }, &ShareProfileApi::handleGetProfile);
	handler(Access::ANY, METHOD_GET, { Param::exact("default") }, &ShareProfileApi::handleGetDefaultProfile);

	handler(Access::SHARE_EDIT, METHOD_POST, {}, &ShareProfileApi::handleUnsupported);
	handler(Access::SHARE_EDIT, METHOD_PATCH, { Param::number("id_param") }, &ShareProfileApi::handleUnsupported);
	handler(Access::SHARE_EDIT, METHOD_DELETE, { Param::number("id_param") }, &ShareProfileApi::handleUnsupported);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::number("id_param"), Param::exact("default") }, &ShareProfileApi::handleSetDefaultProfile);
}

json ShareProfileApi::serializeProfile() {
	int64_t size = 0;
	size_t files = 0;
	if(auto sm = ShareManager::getInstance()) {
		size = sm->getShareSize();
		files = sm->getSharedFiles();
	}

	return {
		{ "id", DEFAULT_PROFILE },
		{ "name", "Default" },
		{ "str", "Default" },
		{ "default", true },
		{ "size", size },
		{ "files", files }
	};
}

json ShareProfileApi::serializeProfileSimple() {
	return { { "id", DEFAULT_PROFILE }, { "str", "Default" } };
}

int ShareProfileApi::handleGetProfiles(ApiRequest& request) {
	request.setResponseBody(json::array({ serializeProfile() }));
	return status::ok;
}

int ShareProfileApi::handleGetProfile(ApiRequest& request) {
	if(request.getTokenParam() != static_cast<size_t>(DEFAULT_PROFILE)) {
		throw RequestException(status::not_found, "Share profile " + request.getStringParam("id_param") + " was not found");
	}

	request.setResponseBody(serializeProfile());
	return status::ok;
}

int ShareProfileApi::handleGetDefaultProfile(ApiRequest& request) {
	request.setResponseBody(serializeProfile());
	return status::ok;
}

int ShareProfileApi::handleSetDefaultProfile(ApiRequest& request) {
	if(request.getTokenParam() != static_cast<size_t>(DEFAULT_PROFILE)) {
		throw RequestException(status::not_found, "Share profile " + request.getStringParam("id_param") + " was not found");
	}

	return status::no_content;
}

int ShareProfileApi::handleUnsupported(ApiRequest& request) {
	request.setResponseErrorStr("This client has one share and no share profiles to add, change or remove");
	return status::not_implemented;
}

}
}
