/*
 * Copyright (C) 2011-2024 AirDC++ Project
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
#include <dcpp/web/modules/SessionApi.h>

#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/web/api/Serializer.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/SystemApi.h>
#include <dcpp/web/modules/WebUserUtils.h>
#include <dcpp/util/Util.h>

namespace dcpp {
namespace web {

namespace {

constexpr uint64_t maxInactivityMinutes = 60ULL * 24 * 365;

const char* typeToString(Session::SessionType type) {
	switch(type) {
	case Session::TYPE_BASIC_AUTH: return "basic_auth";
	case Session::TYPE_PLAIN: return "plain";
	case Session::TYPE_SECURE: return "secure";
	case Session::TYPE_EXTENSION: return "extension";
	}
	return "";
}

}

SessionApi::SessionApi(Session* s) : SubscribableApiModule(s, Access::ADMIN) {
	createSubscriptions({ "session_created", "session_removed" });

	// There is a session already, so these are refused.
	handler(Access::ANY, METHOD_POST, { Param::exact("authorize") }, &SessionApi::failAuthenticatedRequest);
	handler(Access::ANY, METHOD_POST, { Param::exact("socket") }, &SessionApi::failAuthenticatedRequest);

	handler(Access::ANY, METHOD_POST, { Param::exact("activity") }, &SessionApi::handleActivity);
	handler(Access::ANY, METHOD_GET, { Param::exact("self") }, &SessionApi::handleGetCurrentSession);
	handler(Access::ANY, METHOD_DELETE, { Param::exact("self") }, &SessionApi::handleRemoveCurrentSession);

	handler(Access::ADMIN, METHOD_GET, {}, &SessionApi::handleGetSessions);
	handler(Access::ADMIN, METHOD_GET, { Param::number("id_param") }, &SessionApi::handleGetSession);
	handler(Access::ADMIN, METHOD_DELETE, { Param::number("id_param") }, &SessionApi::handleRemoveSession);

	s->getServer()->getUserManager().addListener(this);
}

SessionApi::~SessionApi() {
	session->getServer()->getUserManager().removeListener(this);
}

int SessionApi::failAuthenticatedRequest(ApiRequest& request) {
	request.setResponseErrorStr("This method can't be used after authentication");
	return status::precondition_failed;
}

int SessionApi::handleActivity(ApiRequest& request) {
	// The call itself counts as activity; the session's expiry is reset by the router.
	if(JsonUtil::getOptionalFieldDefault<bool>("user_active", request.getRequestBody(), false)) {
		session->getServer()->noteUserActivity();
	}
	return status::no_content;
}

int SessionApi::handleRemoveCurrentSession(ApiRequest& request) {
	return logout(request, request.getSession());
}

int SessionApi::logout(ApiRequest& request, const SessionPtr& target) {
	if(target->getSessionType() == Session::TYPE_BASIC_AUTH) {
		request.setResponseErrorStr("Sessions using basic authentication can't be deleted");
		return status::bad_request;
	}

	session->getServer()->getUserManager().logout(target);
	return status::no_content;
}

SessionPtr SessionApi::parseSessionParam(ApiRequest& request) {
	const auto id = request.getTokenParam();
	auto s = id > 0xFFFFFFFFULL ? nullptr : session->getServer()->getUserManager().getSession(static_cast<LocalSessionId>(id));
	if(!s) {
		throw RequestException(status::not_found, "Session " + std::to_string(id) + " was not found");
	}
	return s;
}

int SessionApi::handleGetSessions(ApiRequest& request) {
	auto list = json::array();
	for(const auto& s: session->getServer()->getUserManager().getSessions()) {
		list.push_back(serializeSession(s));
	}
	request.setResponseBody(list);
	return status::ok;
}

int SessionApi::handleGetSession(ApiRequest& request) {
	request.setResponseBody(serializeSession(parseSessionParam(request)));
	return status::ok;
}

int SessionApi::handleRemoveSession(ApiRequest& request) {
	return logout(request, parseSessionParam(request));
}

int SessionApi::handleGetCurrentSession(ApiRequest& request) {
	request.setResponseBody(serializeSession(request.getSession()));
	return status::ok;
}

int SessionApi::handleLogin(RouterRequest& router) {
	auto& request = router.apiRequest;
	auto& manager = *WebServerManager::getInstance();
	auto& um = manager.getUserManager();
	const auto& body = request.getRequestBody();

	const auto grantType = JsonUtil::getOptionalFieldDefault<std::string>("grant_type", body, "password");
	auto inactivity = JsonUtil::getOptionalFieldDefault<uint64_t>("max_inactivity", body,
		manager.getSettings().get(WebServerSettings::DEFAULT_SESSION_IDLE_TIMEOUT).uint64());
	inactivity = std::min(inactivity, maxInactivityMinutes);

	const auto type = router.isSecure ? Session::TYPE_SECURE : Session::TYPE_PLAIN;
	SessionPtr session;

	if(grantType == "password") {
		const auto username = JsonUtil::getField<std::string>("username", body, false);
		const auto password = JsonUtil::getField<std::string>("password", body, false);

		try {
			session = um.authenticateSession(username, password, type, inactivity, router.ip);
		} catch(const std::domain_error& e) {
			request.setResponseErrorStr(e.what());
			return status::unauthorized;
		}
	} else if(grantType == "refresh_token") {
		const auto token = JsonUtil::getField<std::string>("refresh_token", body, false);

		try {
			session = um.authenticateWithRefreshToken(token, type, inactivity, router.ip);
		} catch(const std::domain_error& e) {
			request.setResponseErrorStr(e.what());
			return status::bad_request;
		}
	} else {
		JsonUtil::throwError("grant_type", JsonException::ERROR_INVALID, "Invalid grant_type");
	}

	if(router.authenticationCallback) {
		(*router.authenticationCallback)(session);
	}

	request.setResponseBody(serializeLoginInfo(session, um.createRefreshToken(session->getUser())));
	return status::ok;
}

int SessionApi::handleSocketConnect(RouterRequest& router) {
	auto& request = router.apiRequest;
	if(!router.authenticationCallback) {
		request.setResponseErrorStr("This method may be called only via a websocket");
		return status::bad_request;
	}

	const auto token = JsonUtil::getField<std::string>("auth_token", request.getRequestBody(), false);
	auto session = token.compare(0, 6, "basic:") == 0 ? nullptr : WebServerManager::getInstance()->getUserManager().getSession(token);
	if(!session) {
		request.setResponseErrorStr("Invalid session token");
		return status::bad_request;
	}

	if((session->getSessionType() == Session::TYPE_SECURE) != router.isSecure) {
		request.setResponseErrorStr("Invalid protocol");
		return status::bad_request;
	}

	(*router.authenticationCallback)(session);

	request.setResponseBody(serializeLoginInfo(session, std::string()));
	return status::ok;
}

json SessionApi::serializeUser(const WebUserPtr& user) {
	return Serializer::serializeItem(user, WebUserUtils::propertyHandler);
}

json SessionApi::serializeLoginInfo(const SessionPtr& session, const std::string& refreshToken) {
	json ret = {
		{ "session_id", session->getId() },
		{ "auth_token", session->getAuthToken() },
		{ "token_type", "Bearer" },
		{ "user", serializeUser(session->getUser()) },
		{ "system_info", SystemApi::getSystemInfo() },
		{ "wizard_pending", false },
	};

	if(!refreshToken.empty()) {
		ret["refresh_token"] = refreshToken;
	}
	return ret;
}

json SessionApi::serializeSession(const SessionPtr& session) {
	return {
		{ "id", session->getId() },
		{ "type", typeToString(session->getSessionType()) },
		{ "last_activity", TimerManager::elapsed(GET_TICK(), session->getLastActivity()) },
		{ "ip", session->getIp() },
		{ "user", serializeUser(session->getUser()) },
	};
}

void SessionApi::on(WebUserManagerListener::SessionCreated, const SessionPtr& s) noexcept {
	maybeSend("session_created", [&s] {
		return json({ { "session", serializeSession(s) } });
	});
}

void SessionApi::on(WebUserManagerListener::SessionRemoved, const SessionPtr& s, int reason) noexcept {
	maybeSend("session_removed", [&] {
		return json({
			{ "session", serializeSession(s) },
			{ "timed_out", reason == static_cast<int>(WebUserManager::SessionRemovalReason::TIMEOUT) },
		});
	});
}

}
}
