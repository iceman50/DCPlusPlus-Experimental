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

#ifndef DCPLUSPLUS_DCPP_WEB_WEB_USER_API_H
#define DCPLUSPLUS_DCPP_WEB_WEB_USER_API_H

#include <dcpp/web/api/ApiModule.h>
#include <dcpp/web/api/ListViewController.h>
#include <dcpp/web/api/WebUserManager.h>

namespace dcpp {
namespace web {

/** "web_users": the accounts that can log in to the web API. For administrators only. */
class WebUserApi : public SubscribableApiModule, private WebUserManagerListener {
public:
	explicit WebUserApi(Session* session);
	~WebUserApi() override;

private:
	int handleGetUsers(ApiRequest& request);
	int handleGetUser(ApiRequest& request);
	int handleAddUser(ApiRequest& request);
	int handleUpdateUser(ApiRequest& request);
	int handleRemoveUser(ApiRequest& request);

	WebUserList getUsers() const noexcept;
	WebUserPtr parseUserNameParam(ApiRequest& request);
	static bool wouldLeaveNoAdmin(WebUserManager& um, const WebUserPtr& changed, bool stillAdmin);

	void on(WebUserManagerListener::UserAdded, const WebUserPtr& user) noexcept override;
	void on(WebUserManagerListener::UserUpdated, const WebUserPtr& user) noexcept override;
	void on(WebUserManagerListener::UserRemoved, const WebUserPtr& user) noexcept override;

	WebUserManager& um;
	ListViewController<WebUserPtr> view;
};

}
}

#endif
