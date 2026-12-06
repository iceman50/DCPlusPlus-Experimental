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

#ifndef DCPLUSPLUS_DCPP_WEB_SESSION_H
#define DCPLUSPLUS_DCPP_WEB_SESSION_H

#include <dcpp/core/Speaker.h>
#include <dcpp/web/api/Forward.h>
#include <dcpp/web/api/Json.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>

namespace dcpp {
namespace web {

class SessionListener {
public:
	virtual ~SessionListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> SocketConnected;
	typedef X<1> SocketDisconnected;

	virtual void on(SocketConnected, const std::shared_ptr<WebSocketConnection>&) noexcept { }
	virtual void on(SocketDisconnected) noexcept { }
};

/**
 * A logged-in user's state on the server: who they are, how they authenticated, when they were last
 * seen, the WebSocket attached to the session (if any) and the API modules created for it.
 */
class Session : public Speaker<SessionListener> {
public:
	enum SessionType {
		/** Each request carried the user name and password; the session is made on the first one. */
		TYPE_BASIC_AUTH,
		/** Logged in over plain HTTP. */
		TYPE_PLAIN,
		/** Logged in over TLS. */
		TYPE_SECURE,
		/** Reserved for extensions. */
		TYPE_EXTENSION
	};

	/**
	 * @param token what the client presents to use the session
	 * @param maxInactivityMinutes how long the session may go unused before it expires; 0 for never
	 */
	Session(const WebUserPtr& user, const std::string& token, SessionType type, WebServerManager* server,
		uint64_t maxInactivityMinutes, const std::string& ip);
	~Session();

	Session(const Session&) = delete;
	Session& operator=(const Session&) = delete;

	LocalSessionId getId() const noexcept { return id; }
	const std::string& getAuthToken() const noexcept { return token; }
	SessionType getSessionType() const noexcept { return sessionType; }
	const std::string& getIp() const noexcept { return ip; }
	const WebUserPtr& getUser() const noexcept { return user; }
	WebServerManager* getServer() const noexcept { return server; }
	uint64_t getStarted() const noexcept { return started; }
	uint64_t getLastActivity() const noexcept { return lastActivity; }

	void updateActivity() noexcept;
	/** A session with a connected socket doesn't expire. */
	bool isTimeout(uint64_t tick) const noexcept;

	/** Run the request in the module it names (creating the module on first use). */
	int handleRequest(ApiRequest& request);
	ApiModule* getModule(const std::string& name);

	// ---- The WebSocket ----

	void onSocketConnected(const std::shared_ptr<WebSocketConnection>& socket) noexcept;
	void onSocketDisconnected() noexcept;
	std::shared_ptr<WebSocketConnection> getSocket() const noexcept;
	bool hasSocket() const noexcept;
	/** Queue a message for the socket; false when there is none or it can't take more. */
	bool sendJson(const json& message);

private:
	const LocalSessionId id;
	const std::string token;
	const SessionType sessionType;
	const std::string ip;
	const WebUserPtr user;
	WebServerManager* const server;
	const uint64_t maxInactivity;
	const uint64_t started;
	std::atomic<uint64_t> lastActivity;

	mutable std::mutex mutex;
	std::shared_ptr<WebSocketConnection> socket;
	std::map<std::string, std::unique_ptr<ApiModule>> modules;
	// Modules are created and destroyed under this lock, never while handling a request in another one.
	std::mutex moduleMutex;
};

}
}

#endif
