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

#ifndef DCPLUSPLUS_DCPP_WEB_USER_API_H
#define DCPLUSPLUS_DCPP_WEB_USER_API_H

#include <dcpp/hub/ClientManagerListener.h>
#include <dcpp/user/UserMatchManager.h>
#include <dcpp/web/api/ApiModule.h>

#include <map>
#include <mutex>

namespace dcpp {
namespace web {

/** "users": people known to the client, whatever hub they are in. */
class UserApi : public SubscribableApiModule, private ClientManagerListener, private UserMatchManagerListener {
public:
	explicit UserApi(Session* session);
	~UserApi() override;

private:
	int handleGetUser(ApiRequest& request);
	int handleSearchNicks(ApiRequest& request);
	int handleSearchHintedUser(ApiRequest& request);
	int handleGetIgnores(ApiRequest& request);
	int handleIgnore(ApiRequest& request);
	int handleUnignore(ApiRequest& request);
	int handleGrantSlot(ApiRequest& request);

	void on(ClientManagerListener::UserConnected, const UserPtr& user) noexcept override;
	void on(ClientManagerListener::UserUpdated, const OnlineUser& user) noexcept override;
	void on(ClientManagerListener::UserDisconnected, const UserPtr& user) noexcept override;
	void on(UserMatchManagerListener::ListChanged) noexcept override;

	// Who was ignored when the definitions were last looked at, to tell what changed.
	std::mutex ignoreMutex;
	std::map<CID, UserPtr> ignored;
};

}
}

#endif
