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

#ifndef DCPLUSPLUS_DCPP_WEB_USER_H
#define DCPLUSPLUS_DCPP_WEB_USER_H

#include <dcpp/web/api/Access.h>
#include <dcpp/web/api/Forward.h>

#include <atomic>
#include <ctime>
#include <mutex>

namespace dcpp {
namespace web {

/**
 * An account for the web API. The password is kept only as a salted, slow hash (see PasswordHash),
 * so the file that stores it can't be used to log in anywhere that accepts the password.
 * Everything here may be called from any thread.
 */
class WebUser {
public:
	/** The longest user name accepted. */
	static constexpr size_t maxNameLength = 64;

	/** A new user without a password: it can't log in until one is set. */
	explicit WebUser(const std::string& name, bool admin = false);

	const std::string& getUserName() const noexcept { return userName; }
	/** The id of the user in the API (list views use it). */
	const std::string& getToken() const noexcept { return userName; }

	time_t getLastLogin() const noexcept { return lastLogin; }
	void setLastLogin(time_t t) noexcept { lastLogin = t; }

	int getActiveSessions() const noexcept { return activeSessions; }
	void addSession() noexcept { ++activeSessions; }
	void removeSession() noexcept { if(activeSessions > 0) --activeSessions; }

	bool hasPermission(Access access) const noexcept;
	bool isAdmin() const noexcept;
	/** Replace the permissions with the named ones; unknown names are ignored. */
	void setPermissions(const std::vector<std::string>& names) noexcept;
	AccessList getPermissions() const noexcept;
	int countPermissions() const noexcept;
	static std::vector<std::string> permissionsToStringList(const AccessList& permissions);

	/** Hash and store a new password. Takes a fraction of a second. */
	void setPassword(const std::string& plain);
	/** Store a hash made earlier (when loading); false when it isn't a valid hash. */
	bool setPasswordHash(const std::string& stored) noexcept;
	std::string getPasswordHash() const;
	bool matchPassword(const std::string& plain) const noexcept;

	/** Letters, digits and underscores, up to maxNameLength of them. */
	static bool validateUsername(const std::string& name) noexcept;

	WebUser(const WebUser&) = delete;
	WebUser& operator=(const WebUser&) = delete;

private:
	const std::string userName;
	std::atomic<time_t> lastLogin { 0 };
	std::atomic<int> activeSessions { 0 };
	std::atomic<uint32_t> permissions { 0 };

	mutable std::mutex mutex;
	std::string passwordHash;
};

}
}

#endif
