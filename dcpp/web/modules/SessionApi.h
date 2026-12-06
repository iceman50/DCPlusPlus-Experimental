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

#ifndef DCPLUSPLUS_DCPP_WEB_SESSION_API_H
#define DCPLUSPLUS_DCPP_WEB_SESSION_API_H

#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/ApiModule.h>
#include <dcpp/web/api/WebUserManager.h>

namespace dcpp {
namespace web {

/** "sessions": logging in and out, and looking at (or ending) the sessions of other users. */
class SessionApi : public SubscribableApiModule, private WebUserManagerListener {
public:
	explicit SessionApi(Session* session);
	~SessionApi() override;

	/** POST sessions/authorize, before there is a session. */
	static int handleLogin(RouterRequest& request);
	/** POST sessions/socket: attach the WebSocket to an existing session. */
	static int handleSocketConnect(RouterRequest& request);

	static json serializeLoginInfo(const SessionPtr& session, const std::string& refreshToken);
	static json serializeSession(const SessionPtr& session);
	static json serializeUser(const WebUserPtr& user);

private:
	int failAuthenticatedRequest(ApiRequest& request);
	int handleActivity(ApiRequest& request);
	int handleGetCurrentSession(ApiRequest& request);
	int handleRemoveCurrentSession(ApiRequest& request);
	int handleGetSessions(ApiRequest& request);
	int handleGetSession(ApiRequest& request);
	int handleRemoveSession(ApiRequest& request);

	int logout(ApiRequest& request, const SessionPtr& target);
	SessionPtr parseSessionParam(ApiRequest& request);

	void on(WebUserManagerListener::SessionCreated, const SessionPtr& session) noexcept override;
	void on(WebUserManagerListener::SessionRemoved, const SessionPtr& session, int reason) noexcept override;
};

}
}

#endif
