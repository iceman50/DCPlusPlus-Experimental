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

#ifndef DCPLUSPLUS_DCPP_WEB_SERVER_H
#define DCPLUSPLUS_DCPP_WEB_SERVER_H

#include <dcpp/web/server/HttpMessage.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

typedef struct ssl_ctx_st SSL_CTX;

namespace dcpp {
namespace web {

using std::string;

/**
 * One WebSocket as the API layer sees it. The connection thread owns the socket; everything here is
 * safe to call from any thread, and a send never blocks on the peer: frames wait in a bounded queue
 * and a peer that doesn't keep up is disconnected.
 */
class WebSocketConnection {
public:
	/** What may wait to be written before the peer is judged too slow and dropped. */
	static constexpr size_t maxQueuedBytes = 16 * 1024 * 1024;

	WebSocketConnection(uint64_t id, const string& ip, bool secure);

	uint64_t id() const noexcept { return connId; }
	const string& ip() const noexcept { return remoteIp; }
	bool secure() const noexcept { return isSecure; }
	bool isOpen() const;

	/** The largest message taken from the peer from here on; 0 for the server's limit. */
	void setMaxMessage(size_t bytes) noexcept { messageLimit = bytes; }
	size_t maxMessage() const noexcept { return messageLimit; }

	/** Queue a text message (must be valid UTF-8). False when the socket is closed or the peer too slow. */
	bool send(const string& text);

	/** Start a closing handshake; the socket is dropped once the peer answers or a short time has passed. */
	void close(uint16_t code, const string& reason = string());

	/** The API layer's per-socket state (the session this socket belongs to). */
	void setUserData(std::shared_ptr<void> data);
	std::shared_ptr<void> userData() const;

	// ---- For the connection thread ----

	void setWake(std::function<void ()> wake);
	/** Take all queued frames. closeQueued is set when a close frame is among them. */
	void takeOutgoing(string& frames, bool& closeQueued);
	bool hasOutgoing() const;
	/** Queue a control frame the thread itself needs to send (pong), ahead of nothing in particular. */
	void queueRaw(const string& frame);
	void markClosed();

private:
	void push(string frame, bool isClose);

	const uint64_t connId;
	const string remoteIp;
	const bool isSecure;
	std::atomic<size_t> messageLimit { 0 };

	mutable std::mutex mutex;
	std::deque<string> queue;
	size_t queuedBytes = 0;
	bool open = true;
	bool closeFrameQueued = false;
	std::function<void ()> wakeF;
	std::shared_ptr<void> user;
};

struct ConnectionInfo {
	string ip;
	bool secure = false;
};

/** What the server asks of the application. Every call comes from a connection thread. */
class WebServerHandler {
public:
	virtual ~WebServerHandler() = default;

	/** The largest body this request may carry; decided from the headers, before any of it is read. */
	virtual size_t maxBodySize(const HttpRequest& request, const ConnectionInfo& info) = 0;

	/** Answer an HTTP request. May block (the connection thread waits). */
	virtual HttpResponse handleHttp(const HttpRequest& request, const ConnectionInfo& info) = 0;

	/** Decide a WebSocket upgrade. Return false and fill in `refusal` to turn it down. */
	virtual bool acceptWebSocket(const HttpRequest& request, const ConnectionInfo& info, HttpResponse& refusal) = 0;

	/** The upgrade request is passed along so the application can see the path and headers the socket was opened with. */
	virtual void webSocketOpened(const std::shared_ptr<WebSocketConnection>& socket, const HttpRequest& request) = 0;
	/** A complete text message. Must not block for long: hand the work to another thread. */
	virtual void webSocketMessage(const std::shared_ptr<WebSocketConnection>& socket, const string& text) = 0;
	/** Called once, after the socket has gone; send() on it fails from here on. */
	virtual void webSocketClosed(const std::shared_ptr<WebSocketConnection>& socket) = 0;
};

/**
 * A small HTTP/1.1 and WebSocket server with one thread per connection, for the few clients of the
 * web API. All the limits are here: connections in total and per address, header and body sizes
 * (through the parser), and time limits for every phase, so a peer that stalls costs a thread for a
 * bounded time and never memory without bound.
 */
class WebServer {
public:
	struct Limits {
		size_t maxConnections = 128;
		size_t maxConnectionsPerIp = 32;
		size_t maxWebSocketMessage = 16 * 1024 * 1024;

		uint32_t tlsHandshakeTimeoutMs = 10000;
		/** From the first byte of a request to the end of its headers. */
		uint32_t headerTimeoutMs = 30000;
		/** With no new bytes of a request body. */
		uint32_t bodyIdleTimeoutMs = 30000;
		/** Waiting for the next request on a connection that has served one. */
		uint32_t keepAliveTimeoutMs = 60000;
		/** Waiting for the first request of a new connection. */
		uint32_t firstRequestTimeoutMs = 20000;
		/** With no progress writing a response. */
		uint32_t writeTimeoutMs = 30000;

		uint32_t pingIntervalMs = 30000;
		uint32_t pongTimeoutMs = 10000;
		/** How long to wait for the peer's close frame after sending ours. */
		uint32_t closeTimeoutMs = 3000;
	};

	explicit WebServer(WebServerHandler& handler);
	WebServer(WebServerHandler& handler, const Limits& limits);
	~WebServer();
	WebServer(const WebServer&) = delete;
	WebServer& operator=(const WebServer&) = delete;

	/**
	 * Start accepting connections. The bind address is "" (every interface), "localhost" (IPv4 and
	 * IPv6 loopback), an IPv4 address, or an IPv6 address; an IPv6 address also opens IPv4 loopback so
	 * that no wider IPv4 address is ever exposed by accident. Port "0" lets the system choose.
	 * @param tls null for plain HTTP; otherwise a server context that outlives this server
	 * @return the port that was bound
	 * @throws SocketException when nothing could be bound, std::invalid_argument for a bad address
	 */
	string listen(const string& bindAddress, const string& port, SSL_CTX* tls);

	/** Replace the limits; only takes effect for connections made after the next listen(), so call it before listening. */
	void setLimits(const Limits& l) { limits = l; }

	/** Close the listeners and all connections, wait for the threads, and return. Safe to repeat. */
	void stop();

	bool isListening() const;
	size_t connectionCount() const;

	/** Split a bind address into what the socket needs; throws std::invalid_argument. */
	static void parseBindAddress(const string& bind, string& ip4, string& ip6, bool& v4only);

private:
	class Connection;
	class Listener;
	friend class Connection;
	friend class Listener;

	bool addConnection(const string& ip);
	void connectionFinished(const string& ip);
	void reap(bool all);

	WebServerHandler& handler;
	Limits limits;
	std::atomic<bool> stopping { false };
	std::atomic<uint64_t> nextConnectionId { 1 };

	mutable std::mutex mutex;
	std::vector<std::unique_ptr<Listener>> listeners;
	std::vector<std::unique_ptr<Connection>> connections;
	std::map<string, size_t> perIp;
	size_t connectionTotal = 0;
};

}
}

#endif
