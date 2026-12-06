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
#include <dcpp/web/modules/WebUserApi.h>

#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/Serializer.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/SessionApi.h>
#include <dcpp/web/modules/WebUserUtils.h>

namespace dcpp {
namespace web {

namespace {

const char* const userNameParam = "username";

}

WebUserApi::WebUserApi(Session* s) : SubscribableApiModule(s, Access::ADMIN), um(s->getServer()->getUserManager()),
	view("web_user_view", this, WebUserUtils::propertyHandler, [this] { return getUsers(); }) {
	createSubscriptions({ "web_user_added", "web_user_updated", "web_user_removed" });

	handler(Access::ADMIN, METHOD_GET, {}, &WebUserApi::handleGetUsers);
	handler(Access::ADMIN, METHOD_POST, {}, &WebUserApi::handleAddUser);
	handler(Access::ADMIN, METHOD_GET, { Param::word(userNameParam) }, &WebUserApi::handleGetUser);
	handler(Access::ADMIN, METHOD_PATCH, { Param::word(userNameParam) }, &WebUserApi::handleUpdateUser);
	handler(Access::ADMIN, METHOD_DELETE, { Param::word(userNameParam) }, &WebUserApi::handleRemoveUser);

	um.addListener(this);
}

WebUserApi::~WebUserApi() {
	um.removeListener(this);
}

int WebUserApi::handleGetUsers(ApiRequest& request) {
	request.setResponseBody(Serializer::serializeItemList(WebUserUtils::propertyHandler, getUsers()));
	return status::ok;
}

WebUserList WebUserApi::getUsers() const noexcept {
	return um.getUsers();
}

WebUserPtr WebUserApi::parseUserNameParam(ApiRequest& request) {
	const auto& name = request.getStringParam(userNameParam);
	auto user = um.getUser(name);
	if(!user) {
		throw RequestException(status::not_found, "User " + name + " was not found");
	}
	return user;
}

int WebUserApi::handleGetUser(ApiRequest& request) {
	request.setResponseBody(SessionApi::serializeUser(parseUserNameParam(request)));
	return status::ok;
}

// Whether the account that is changed (or removed) was the last administrator and no longer is.
bool WebUserApi::wouldLeaveNoAdmin(WebUserManager& um, const WebUserPtr& changed, bool stillAdmin) {
	if(stillAdmin || !changed->isAdmin()) {
		return false;
	}

	for(const auto& u: um.getUsers()) {
		if(u != changed && u->isAdmin()) {
			return false;
		}
	}
	return true;
}

int WebUserApi::handleAddUser(ApiRequest& request) {
	const auto& body = request.getRequestBody();

	const auto name = JsonUtil::getField<std::string>("username", body, false);
	if(!WebUser::validateUsername(name)) {
		JsonUtil::throwError("username", JsonException::ERROR_INVALID,
			"The username should only contain letters, digits and underscores (up to " + std::to_string(WebUser::maxNameLength) + " of them)");
	}

	if(um.hasUser(name)) {
		JsonUtil::throwError("username", JsonException::ERROR_EXISTS, "User with the same name exists already");
	}

	const auto password = JsonUtil::getField<std::string>("password", body, false);

	std::vector<std::string> permissions;
	const auto& permissionsJson = JsonUtil::rawField("permissions", body, false);
	if(!permissionsJson.is_null()) {
		permissions = JsonUtil::parseValue<std::vector<std::string>>("permissions", permissionsJson, true);
	}

	auto user = std::make_shared<WebUser>(name);
	user->setPassword(password);
	user->setPermissions(permissions);

	if(!um.addUser(user)) {
		JsonUtil::throwError("username", JsonException::ERROR_EXISTS, "User with the same name exists already");
	}

	request.setResponseBody(SessionApi::serializeUser(user));
	return status::ok;
}

int WebUserApi::handleUpdateUser(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	auto user = parseUserNameParam(request);

	bool changed = false;

	const auto password = JsonUtil::getOptionalField<std::string>("password", body);
	const auto& permissionsJson = JsonUtil::rawField("permissions", body, false);
	std::vector<std::string> permissions;
	const bool setPermissions = !permissionsJson.is_null();
	if(setPermissions) {
		permissions = JsonUtil::parseValue<std::vector<std::string>>("permissions", permissionsJson, true);

		const bool admin = std::find(permissions.begin(), permissions.end(), accessToString(Access::ADMIN)) != permissions.end();
		if(wouldLeaveNoAdmin(um, user, admin)) {
			JsonUtil::throwError("permissions", JsonException::ERROR_INVALID, "The last administrator account can't lose the administrator permission");
		}
	}

	if(password) {
		user->setPassword(*password);
		changed = true;
	}

	if(setPermissions) {
		user->setPermissions(permissions);
		changed = true;
	}

	if(changed) {
		// The user's other sessions and refresh tokens end, unless the user is editing their own account.
		um.updateUser(user, session->getUser() != user);
	}

	request.setResponseBody(SessionApi::serializeUser(user));
	return status::ok;
}

int WebUserApi::handleRemoveUser(ApiRequest& request) {
	const auto& name = request.getStringParam(userNameParam);
	auto user = um.getUser(name);
	if(!user) {
		request.setResponseErrorStr("User " + name + " was not found");
		return status::not_found;
	}

	if(wouldLeaveNoAdmin(um, user, false)) {
		request.setResponseErrorStr("The last administrator account can't be removed");
		return status::bad_request;
	}

	um.removeUser(name);
	return status::no_content;
}

void WebUserApi::on(WebUserManagerListener::UserAdded, const WebUserPtr& user) noexcept {
	view.onItemAdded(user);
	maybeSend("web_user_added", [&] { return SessionApi::serializeUser(user); });
}

void WebUserApi::on(WebUserManagerListener::UserUpdated, const WebUserPtr& user) noexcept {
	view.onItemUpdated(user, toPropertyIdSet(WebUserUtils::properties));
	maybeSend("web_user_updated", [&] { return SessionApi::serializeUser(user); });
}

void WebUserApi::on(WebUserManagerListener::UserRemoved, const WebUserPtr& user) noexcept {
	view.onItemRemoved(user);
	maybeSend("web_user_removed", [&] { return SessionApi::serializeUser(user); });
}

}
}
