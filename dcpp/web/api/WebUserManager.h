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

#ifndef DCPLUSPLUS_DCPP_WEB_USER_MANAGER_H
#define DCPLUSPLUS_DCPP_WEB_USER_MANAGER_H

#include <dcpp/core/Speaker.h>
#include <dcpp/web/api/Forward.h>
#include <dcpp/web/api/Session.h>

#include <atomic>
#include <deque>
#include <map>
#include <mutex>
#include <shared_mutex>

namespace dcpp {
namespace web {

class WebUserManagerListener {
public:
	virtual ~WebUserManagerListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> UserAdded;
	typedef X<1> UserUpdated;
	typedef X<2> UserRemoved;
	typedef X<3> SessionCreated;
	/** The reason is a WebUserManager::SessionRemovalReason. */
	typedef X<4> SessionRemoved;

	virtual void on(UserAdded, const WebUserPtr&) noexcept { }
	virtual void on(UserUpdated, const WebUserPtr&) noexcept { }
	virtual void on(UserRemoved, const WebUserPtr&) noexcept { }
	virtual void on(SessionCreated, const SessionPtr&) noexcept { }
	virtual void on(SessionRemoved, const SessionPtr&, int) noexcept { }
};

/**
 * Web users, their sessions and their refresh tokens.
 *
 * A login makes a session with a random token. A refresh token (valid 30 days, used once and replaced)
 * lets a client log in again without the password. Tokens are kept only as hashes, in memory and in
 * the file, so reading the file gives no way in. Wrong passwords are counted per address and logins
 * from an address with too many recent failures are refused for a while.
 */
class WebUserManager : public Speaker<WebUserManagerListener> {
public:
	enum class SessionRemovalReason {
		LOGOUT,
		TIMEOUT,
		/** The user was changed (password, permissions) or removed: the client must log in again. */
		USER_CHANGED,
		SHUTDOWN
	};

	/** Failed logins from one address, per period, before it is refused. */
	static constexpr int authFloodCount = 5;
	static constexpr int authFloodPeriodSeconds = 45;
	static constexpr int refreshTokenValidityDays = 30;
	/** The most sessions at once, so a script that keeps logging in can't use memory without end. */
	static constexpr size_t maxSessions = 500;

	typedef std::function<void (const std::string&)> LogF;

	explicit WebUserManager(WebServerManager* server);
	~WebUserManager();

	void setLogF(LogF f);
	/** Where users and refresh tokens are stored; empty (the default) keeps them in memory only. */
	void setConfigPath(const std::string& path);

	/** Read the users and refresh tokens. A damaged file is reported through the log and leaves the manager empty. */
	void load();
	/** Write them if something changed. */
	void save();

	// ---- Logging in ----

	/**
	 * @throws std::domain_error with a message for the client when the login is refused
	 */
	SessionPtr authenticateSession(const std::string& userName, const std::string& password, Session::SessionType type,
		uint64_t maxInactivityMinutes, const std::string& ip);
	SessionPtr authenticateWithRefreshToken(const std::string& refreshToken, Session::SessionType type,
		uint64_t maxInactivityMinutes, const std::string& ip);

	/**
	 * Find the session for an Authorization header value: "Bearer <token>", "Basic <base64>" or a bare token.
	 * A Basic header makes a session on first use.
	 * @throws std::domain_error when the credentials are wrong
	 */
	SessionPtr parseHttpSession(const std::string& authorization, const std::string& ip);

	std::string createRefreshToken(const WebUserPtr& user);

	// ---- Sessions ----

	SessionPtr getSession(const std::string& token) const noexcept;
	SessionPtr getSession(LocalSessionId id) const noexcept;
	SessionList getSessions() const noexcept;
	size_t getUserSessionCount() const noexcept;
	void logout(const SessionPtr& session);
	/** Remove the sessions that have timed out and the refresh tokens that have expired. */
	void checkExpired(uint64_t tick, time_t now) noexcept;
	/** Remove every session (the server is stopping). */
	void removeAllSessions() noexcept;

	// ---- Users ----

	bool hasUsers() const noexcept;
	bool hasUser(const std::string& userName) const noexcept;
	/** False when a user with the name exists already. */
	bool addUser(const WebUserPtr& user);
	WebUserPtr getUser(const std::string& userName) const noexcept;
	WebUserList getUsers() const noexcept;
	/** Tell everyone that the user changed; with removeSessions the user's sessions and refresh tokens are dropped. */
	void updateUser(const WebUserPtr& user, bool removeSessions);
	bool removeUser(const std::string& userName);

	void setDirty() noexcept { dirty = true; }

private:
	struct TokenInfo {
		WebUserPtr user;
		time_t expiresOn;
	};

	class FloodCounter;

	SessionPtr createSession(const WebUserPtr& user, const std::string& token, Session::SessionType type,
		uint64_t maxInactivityMinutes, const std::string& ip);
	void removeSession(const SessionPtr& session, SessionRemovalReason reason) noexcept;
	void removeRefreshTokens(const WebUserPtr& user) noexcept;
	void removeUserSessions(const WebUserPtr& user) noexcept;
	void log(const std::string& message) const;

	WebServerManager* const server;
	LogF logF;
	std::string configPath;

	mutable std::shared_mutex cs;
	std::map<std::string, WebUserPtr> users;
	std::map<std::string, SessionPtr> sessionsByToken;
	std::map<LocalSessionId, SessionPtr> sessionsById;
	// Keyed by the SHA-256 of the token.
	std::map<std::string, TokenInfo> refreshTokens;

	std::unique_ptr<FloodCounter> floodCounter;
	std::atomic<bool> dirty { false };
	std::mutex fileMutex;
	std::mutex saveMutex;
};

}
}

#endif
