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
#include <dcpp/web/server/WebServer.h>

#include <dcpp/connection/socket/SSLSocket.h>
#include <dcpp/connection/socket/Socket.h>
#include <dcpp/core/thread/Thread.h>
#include <dcpp/web/server/HttpParser.h>
#include <dcpp/web/server/WebSocketCodec.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>

namespace dcpp {
namespace web {

namespace {

uint64_t nowMs() {
	return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count());
}

/** How long a wait lasts at most: the longest a thread takes to notice that the server is stopping. */
constexpr uint32_t pollMs = 200;

string jsonQuote(const string& s) {
	string out = "\"";
	for(unsigned char c: s) {
		if(c == '"' || c == '\\') {
			out += '\\';
			out += static_cast<char>(c);
		} else if(c < 0x20) {
			out += ' ';
		} else {
			out += static_cast<char>(c);
		}
	}
	out += '"';
	return out;
}

bool startsWith(const string& s, const char* prefix) {
	return s.compare(0, strlen(prefix), prefix) == 0;
}

}

// ---- WebSocketConnection ------------------------------------------------------------------------

WebSocketConnection::WebSocketConnection(uint64_t id, const string& ip, bool secure) :
	connId(id), remoteIp(ip), isSecure(secure)
{
}

bool WebSocketConnection::isOpen() const {
	std::lock_guard<std::mutex> l(mutex);
	return open;
}

void WebSocketConnection::setUserData(std::shared_ptr<void> data) {
	std::lock_guard<std::mutex> l(mutex);
	user = std::move(data);
}

std::shared_ptr<void> WebSocketConnection::userData() const {
	std::lock_guard<std::mutex> l(mutex);
	return user;
}

void WebSocketConnection::setWake(std::function<void ()> wake) {
	std::lock_guard<std::mutex> l(mutex);
	wakeF = std::move(wake);
}

void WebSocketConnection::push(string frame, bool isClose) {
	std::function<void ()> wake;
	{
		std::lock_guard<std::mutex> l(mutex);
		queuedBytes += frame.size();
		queue.push_back(std::move(frame));
		if(isClose) {
			closeFrameQueued = true;
			open = false;
		}
		wake = wakeF;
	}
	if(wake) {
		wake();
	}
}

bool WebSocketConnection::send(const string& text) {
	bool tooSlow;
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!open) {
			return false;
		}
		tooSlow = queuedBytes + text.size() > maxQueuedBytes;
	}

	if(tooSlow) {
		// The peer isn't reading what is already waiting for it.
		close(ws::CloseCode::PolicyViolation, "Too many unsent messages");
		return false;
	}

	push(ws::buildFrame(ws::OP_TEXT, text), false);
	return true;
}

void WebSocketConnection::close(uint16_t code, const string& reason) {
	{
		std::lock_guard<std::mutex> l(mutex);
		if(closeFrameQueued) {
			return;
		}
	}
	push(ws::buildClose(code, reason), true);
}

void WebSocketConnection::queueRaw(const string& frame) {
	push(frame, false);
}

void WebSocketConnection::takeOutgoing(string& frames, bool& closeQueued) {
	std::lock_guard<std::mutex> l(mutex);
	frames.clear();
	for(const auto& f: queue) {
		frames += f;
	}
	queue.clear();
	queuedBytes = 0;
	closeQueued = closeFrameQueued;
}

bool WebSocketConnection::hasOutgoing() const {
	std::lock_guard<std::mutex> l(mutex);
	return !queue.empty();
}

void WebSocketConnection::markClosed() {
	std::lock_guard<std::mutex> l(mutex);
	open = false;
	queue.clear();
	queuedBytes = 0;
	wakeF = nullptr;
}

// ---- Connection ---------------------------------------------------------------------------------

class WebServer::Connection : public Thread {
public:
	Connection(WebServer& server, std::unique_ptr<Socket> s, bool secure, const string& ip, uint64_t id) :
		server(server), sock(std::move(s)), secure(secure), ip(ip), id(id), finished(false), stop(false)
	{
	}

	void requestStop() {
		stop = true;
		wakeup.signal();
	}

	bool isFinished() const { return finished; }

protected:
	int run() override {
		try {
			serve();
		} catch(const std::exception& e) {
			dcdebug("Web connection %s ended: %s\n", ip.c_str(), e.what());
		} catch(...) {
			dcdebug("Web connection %s ended by an unknown exception\n", ip.c_str());
		}

		sock.reset();
		server.connectionFinished(ip);
		finished = true;
		return 0;
	}

private:
	WebServer& server;
	std::unique_ptr<Socket> sock;
	const bool secure;
	const string ip;
	const uint64_t id;
	std::atomic<bool> finished;
	std::atomic<bool> stop;
	SocketWakeup wakeup;

	bool stopping() const { return stop || server.stopping; }

	void serve();
	void serveHttp(string& pending);
	void serveWebSocket(string& pending, const HttpRequest& request);
	bool tlsHandshake();
	void writeAll(const string& data);
	void respondError(int status, const string& message, const string& path);
	void sendResponse(HttpResponse& response);
	ConnectionInfo info() const {
		ConnectionInfo i;
		i.ip = ip;
		i.secure = secure;
		return i;
	}
};

bool WebServer::Connection::tlsHandshake() {
	const auto deadline = nowMs() + server.limits.tlsHandshakeTimeoutMs;
	while(!sock->waitAccepted(pollMs)) {
		if(stopping() || nowMs() > deadline) {
			return false;
		}
	}
	return true;
}

void WebServer::Connection::serve() {
	if(secure && !tlsHandshake()) {
		return;
	}

	string pending;
	serveHttp(pending);
}

void WebServer::Connection::writeAll(const string& data) {
	size_t done = 0;
	auto lastProgress = nowMs();
	while(done < data.size()) {
		auto w = sock->wait(pollMs, false, true, wakeup);
		if(w.wakeup) {
			wakeup.clear();
		}
		if(w.write) {
			// -1 means "try again": the same buffer and length are offered again on the next turn.
			const int n = sock->write(data.data() + done, static_cast<int>(std::min<size_t>(data.size() - done, 1 << 20)));
			if(n > 0) {
				done += static_cast<size_t>(n);
				lastProgress = nowMs();
			}
		}
		const auto idle = nowMs() - lastProgress;
		if(idle > server.limits.writeTimeoutMs || (stopping() && idle > 2000)) {
			throw SocketException("Write timeout");
		}
	}
}

void WebServer::Connection::sendResponse(HttpResponse& response) {
	writeAll(response.serialize());
}

void WebServer::Connection::respondError(int status, const string& message, const string& path) {
	HttpResponse r;
	r.status = status;
	r.close = true;
	if(startsWith(path, "/api")) {
		r.addHeader("Content-Type", "application/json");
		r.body = "{\"message\":" + jsonQuote(message) + "}";
	} else {
		r.addHeader("Content-Type", "text/plain; charset=utf-8");
		r.body = message;
	}
	r.addHeader("Cache-Control", "no-store");
	try {
		sendResponse(r);
	} catch(const std::exception&) {
		// The peer is gone or too slow; there is nothing else to do for it.
	}
}

void WebServer::Connection::serveHttp(string& pending) {
	const auto& limits = server.limits;
	HttpParser parser(HttpParser::Limits(), [this](const HttpRequest& r) { return server.handler.maxBodySize(r, info()); });
	std::vector<char> buf(16 * 1024);
	bool firstRequest = true;

	for(;;) {
		parser.reset();

		const auto start = nowMs();
		auto firstByteAt = start;
		auto lastProgress = start;
		bool gotBytes = false;

		while(!parser.complete() && !parser.failed()) {
			if(!pending.empty()) {
				const auto used = parser.feed(pending);
				pending.erase(0, used);
				if(used > 0) {
					if(!gotBytes) {
						gotBytes = true;
						firstByteAt = nowMs();
					}
					lastProgress = nowMs();
				}
				if(parser.takeContinueRequest()) {
					writeAll("HTTP/1.1 100 Continue\r\n\r\n");
				}
				continue;
			}

			if(stopping()) {
				return;
			}

			const auto now = nowMs();
			if(!gotBytes) {
				const auto limit = firstRequest ? limits.firstRequestTimeoutMs : limits.keepAliveTimeoutMs;
				if(now - start > limit) {
					return;
				}
			} else if(parser.state() == HttpParser::State::Headers) {
				if(now - firstByteAt > limits.headerTimeoutMs) {
					respondError(408, "The request headers took too long", parser.request().path);
					return;
				}
			} else if(now - lastProgress > limits.bodyIdleTimeoutMs) {
				respondError(408, "The request body stalled", parser.request().path);
				return;
			}

			auto w = sock->wait(pollMs, true, false, wakeup);
			if(w.wakeup) {
				wakeup.clear();
			}
			if(!w.read) {
				continue;
			}

			const int n = sock->read(buf.data(), static_cast<int>(buf.size()));
			if(n == 0) {
				return;
			}
			if(n > 0) {
				pending.append(buf.data(), static_cast<size_t>(n));
			}
		}

		if(parser.failed()) {
			respondError(parser.errorStatus(), parser.errorText(), parser.request().path);
			return;
		}

		firstRequest = false;
		const HttpRequest& request = parser.request();

		if(request.headerHasToken("Upgrade", "websocket")) {
			if(request.method != "GET" || request.versionMinor < 1 || !request.headerHasToken("Connection", "upgrade")) {
				respondError(400, "Invalid WebSocket upgrade request", request.path);
				return;
			}
			if(request.header("Sec-WebSocket-Version") != "13") {
				HttpResponse r;
				r.status = 426;
				r.close = true;
				r.addHeader("Sec-WebSocket-Version", "13");
				try { sendResponse(r); } catch(const std::exception&) { }
				return;
			}
			if(!ws::isValidClientKey(request.header("Sec-WebSocket-Key"))) {
				respondError(400, "Invalid Sec-WebSocket-Key", request.path);
				return;
			}

			HttpResponse refusal;
			if(!server.handler.acceptWebSocket(request, info(), refusal)) {
				refusal.close = true;
				sendResponse(refusal);
				return;
			}

			string accept = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
				"Sec-WebSocket-Accept: " + ws::acceptKey(request.header("Sec-WebSocket-Key")) + "\r\n\r\n";
			writeAll(accept);
			serveWebSocket(pending, request);
			return;
		}

		HttpResponse response;
		try {
			response = server.handler.handleHttp(request, info());
		} catch(const std::exception& e) {
			dcdebug("Web handler threw: %s\n", e.what());
			response = HttpResponse();
			response.status = 500;
			response.addHeader("Content-Type", "text/plain; charset=utf-8");
			response.body = "Internal server error";
		}

		if(request.method == "HEAD") {
			response.headOnly = true;
		}
		response.close = response.close || !request.keepAlive || stopping();
		sendResponse(response);
		if(response.close) {
			return;
		}
	}
}

void WebServer::Connection::serveWebSocket(string& pending, const HttpRequest& request) {
	const auto& limits = server.limits;
	auto socket = std::make_shared<WebSocketConnection>(id, ip, secure);
	socket->setWake([this] { wakeup.signal(); });
	server.handler.webSocketOpened(socket, request);

	ws::Reader reader(limits.maxWebSocketMessage);
	if(!pending.empty()) {
		reader.append(pending);
		pending.clear();
	}

	std::vector<char> buf(16 * 1024);
	string out;
	size_t outDone = 0;

	bool closing = false;			// our close frame has been queued
	bool peerClosed = false;		// the peer's close frame has arrived (or the reader failed)
	uint64_t closeDeadline = 0;
	bool awaitingPong = false;
	auto lastPing = nowMs();
	uint64_t pingSentAt = 0;
	auto lastWrite = nowMs();		// the last time the peer took bytes, or there was nothing to give it

	try {
		for(;;) {
			ws::Event e;
			for(;;) {
				// Asked for each message: signing in raises the limit while the socket is open.
				const auto messageLimit = socket->maxMessage();
				reader.setMaxMessage(messageLimit == 0 ? limits.maxWebSocketMessage : std::min(messageLimit, limits.maxWebSocketMessage));
				if(!reader.next(e)) {
					break;
				}
				switch(e.type) {
				case ws::Event::Type::Text:
					server.handler.webSocketMessage(socket, e.data);
					break;
				case ws::Event::Type::Binary:
					socket->close(ws::CloseCode::Unsupported, "Binary messages are not supported");
					break;
				case ws::Event::Type::Ping:
					socket->queueRaw(ws::buildFrame(ws::OP_PONG, e.data));
					break;
				case ws::Event::Type::Pong:
					awaitingPong = false;
					break;
				case ws::Event::Type::Close:
					peerClosed = true;
					socket->close(e.code == ws::CloseCode::NoStatus ? ws::CloseCode::Normal : e.code);
					break;
				case ws::Event::Type::Error:
					peerClosed = true;
					socket->close(e.code, e.reason);
					break;
				}
			}

			if(outDone == out.size()) {
				bool closeQueued = false;
				out.clear();
				outDone = 0;
				socket->takeOutgoing(out, closeQueued);
				if(closeQueued && !closing) {
					closing = true;
					closeDeadline = nowMs() + limits.closeTimeoutMs;
				}
			}

			if(stopping() && !closing) {
				socket->close(ws::CloseCode::GoingAway, "The server is shutting down");
				// Without this the loop would come back here at once when bytes are still unwritten (the close frame
				// is only taken when they are out), and never reach the wait below.
				closing = true;
				closeDeadline = nowMs() + limits.closeTimeoutMs;
				continue;
			}

			const auto now = nowMs();
			if(closing) {
				const bool flushed = outDone == out.size() && !socket->hasOutgoing();
				if(flushed && (peerClosed || now > closeDeadline)) {
					break;
				}
				// A peer that took nothing for the whole closing period isn't going to read our close frame.
				if(!flushed && now - lastWrite > limits.closeTimeoutMs) {
					break;
				}
				if(now > closeDeadline + limits.writeTimeoutMs) {
					break;
				}
			} else if(awaitingPong && now - pingSentAt > limits.pongTimeoutMs) {
				socket->close(ws::CloseCode::InternalError, "PONG timed out");
				closing = true;
				closeDeadline = now + limits.closeTimeoutMs;
				continue;
			} else if(!awaitingPong && now - lastPing >= limits.pingIntervalMs) {
				socket->queueRaw(ws::buildFrame(ws::OP_PING, string()));
				awaitingPong = true;
				pingSentAt = now;
				lastPing = now;
				continue;
			}

			auto w = sock->wait(pollMs, true, outDone < out.size(), wakeup);
			if(w.wakeup) {
				wakeup.clear();
			}
			if(w.write && outDone < out.size()) {
				const int n = sock->write(out.data() + outDone, static_cast<int>(std::min<size_t>(out.size() - outDone, 1 << 20)));
				if(n > 0) {
					outDone += static_cast<size_t>(n);
					lastWrite = nowMs();
				}
			} else if(outDone == out.size()) {
				lastWrite = nowMs();
			}
			if(w.read) {
				const int n = sock->read(buf.data(), static_cast<int>(buf.size()));
				if(n == 0) {
					break;
				}
				if(n > 0) {
					reader.append(buf.data(), static_cast<size_t>(n));
				}
			}
		}
	} catch(const std::exception& e) {
		dcdebug("Web socket %s ended: %s\n", ip.c_str(), e.what());
	}

	socket->markClosed();
	server.handler.webSocketClosed(socket);
}

// ---- Listener -----------------------------------------------------------------------------------

class WebServer::Listener : public Thread {
public:
	Listener(WebServer& server, SSL_CTX* tls) : server(server), tls(tls), sock(Socket::TYPE_TCP), die(false) { }
	~Listener() override { die = true; join(); }

	string open(const string& bind, const string& portIn) {
		string ip4, ip6;
		bool v4only = false;
		parseBindAddress(bind, ip4, ip6, v4only);
		sock.setV4only(v4only);
		sock.setLocalIp4(ip4);
		sock.setLocalIp6(ip6);
		port = sock.listen(portIn);
		start();
		return port;
	}

	void stopListening() {
		die = true;
		join();
	}

protected:
	int run() override {
		while(!die) {
			try {
				// Every time round: with new connections always waiting, finished threads would pile up.
				server.reap(false);
				if(!sock.wait(pollMs, true, false).first) {
					continue;
				}

				std::unique_ptr<Socket> s;
				if(tls) {
					s.reset(new SSLSocket(tls));
				} else {
					s.reset(new Socket(Socket::TYPE_TCP));
				}
				s->accept(sock);

				const string ip = s->getIp();
				if(server.stopping || !server.addConnection(ip)) {
					continue;
				}

				const auto id = server.nextConnectionId++;
				std::unique_ptr<Connection> c(new Connection(server, std::move(s), tls != nullptr, ip, id));
				auto* raw = c.get();
				{
					std::lock_guard<std::mutex> l(server.mutex);
					server.connections.push_back(std::move(c));
				}
				try {
					raw->start();
				} catch(const std::exception&) {
					server.connectionFinished(ip);
					std::lock_guard<std::mutex> l(server.mutex);
					server.connections.erase(std::remove_if(server.connections.begin(), server.connections.end(),
						[raw](const std::unique_ptr<Connection>& p) { return p.get() == raw; }), server.connections.end());
				}
			} catch(const std::exception& e) {
				// A failed accept (a peer that went away, a handshake that failed at once) is not a reason to stop.
				dcdebug("Web accept failed: %s\n", e.what());
				if(!die) {
					Thread::sleep(20);
				}
			}
		}
		return 0;
	}

private:
	WebServer& server;
	SSL_CTX* tls;
	Socket sock;
	string port;
	std::atomic<bool> die;
};

// ---- WebServer ----------------------------------------------------------------------------------

WebServer::WebServer(WebServerHandler& h) : WebServer(h, Limits()) { }

WebServer::WebServer(WebServerHandler& h, const Limits& l) : handler(h), limits(l) { }

WebServer::~WebServer() {
	stop();
}

void WebServer::parseBindAddress(const string& bind, string& ip4, string& ip6, bool& v4only) {
	ip4.clear();
	ip6.clear();
	v4only = false;

	if(bind.empty()) {
		return;
	}
	if(bind == "localhost") {
		ip4 = "127.0.0.1";
		ip6 = "::1";
		return;
	}

	// An IPv4 address: dotted quad only, so a host name or garbage is never passed on.
	{
		struct in_addr a4;
		if(bind.find(':') == string::npos && inet_pton(AF_INET, bind.c_str(), &a4) == 1) {
			ip4 = bind;
			v4only = true;
			return;
		}
	}
	{
		struct in6_addr a6;
		if(bind.find(':') != string::npos && inet_pton(AF_INET6, bind.c_str(), &a6) == 1) {
			ip6 = bind;
			// The listening code opens an IPv4 socket as well; keep it on loopback so that choosing an
			// IPv6 address never exposes the server on every IPv4 interface.
			ip4 = "127.0.0.1";
			return;
		}
	}

	throw std::invalid_argument("Invalid bind address: " + bind);
}

string WebServer::listen(const string& bindAddress, const string& port, SSL_CTX* tls) {
	if(stopping) {
		throw std::logic_error("The web server is stopping");
	}

	std::unique_ptr<Listener> l(new Listener(*this, tls));
	const auto bound = l->open(bindAddress, port);
	std::lock_guard<std::mutex> g(mutex);
	listeners.push_back(std::move(l));
	return bound;
}

bool WebServer::isListening() const {
	std::lock_guard<std::mutex> l(mutex);
	return !listeners.empty() && !stopping;
}

size_t WebServer::connectionCount() const {
	std::lock_guard<std::mutex> l(mutex);
	return connectionTotal;
}

bool WebServer::addConnection(const string& ip) {
	std::lock_guard<std::mutex> l(mutex);
	if(connectionTotal >= limits.maxConnections) {
		return false;
	}
	auto& n = perIp[ip];
	if(n >= limits.maxConnectionsPerIp) {
		if(n == 0) {
			perIp.erase(ip);
		}
		return false;
	}
	++n;
	++connectionTotal;
	return true;
}

void WebServer::connectionFinished(const string& ip) {
	std::lock_guard<std::mutex> l(mutex);
	if(connectionTotal > 0) {
		--connectionTotal;
	}
	auto i = perIp.find(ip);
	if(i != perIp.end()) {
		if(i->second <= 1) {
			perIp.erase(i);
		} else {
			--i->second;
		}
	}
}

void WebServer::reap(bool all) {
	std::vector<std::unique_ptr<Connection>> done;
	{
		std::lock_guard<std::mutex> l(mutex);
		if(all) {
			done.swap(connections);
		} else {
			for(auto i = connections.begin(); i != connections.end();) {
				if((*i)->isFinished()) {
					done.push_back(std::move(*i));
					i = connections.erase(i);
				} else {
					++i;
				}
			}
		}
	}

	// Threads are joined outside the lock: a finishing connection takes it too.
	for(auto& c: done) {
		if(all) {
			c->requestStop();
		}
		c->join();
	}
}

void WebServer::stop() {
	stopping = true;

	std::vector<std::unique_ptr<Listener>> toStop;
	{
		std::lock_guard<std::mutex> l(mutex);
		toStop.swap(listeners);
	}
	for(auto& l: toStop) {
		l->stopListening();
	}
	toStop.clear();

	reap(true);

	stopping = false;
}

}
}
