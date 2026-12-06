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

// The web server's connection layer over real loopback sockets: HTTP, WebSocket, TLS, limits and shutdown.
#include "testbase.h"

#ifdef _WIN32

#include <atomic>
#include <chrono>
#include <filesystem>
#include <thread>

#include <dcpp/connection/socket/SSLSocket.h>
#include <dcpp/core/crypto/CryptoManager.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/server/TaskPool.h>
#include <dcpp/web/server/WebEncoding.h>
#include <dcpp/web/server/WebServer.h>
#include <dcpp/web/server/WebSocketCodec.h>
#include <dcpp/web/server/WebTls.h>

using namespace dcpp;
using namespace dcpp::web;

namespace {

using clock_type = std::chrono::steady_clock;

struct TestHandler : WebServerHandler {
	std::atomic<int> opened { 0 };
	std::atomic<int> closed { 0 };
	std::atomic<int> requests { 0 };

	size_t maxBodySize(const HttpRequest& r) override {
		return r.path == "/big" ? 1 << 20 : 1024;
	}

	HttpResponse handleHttp(const HttpRequest& r, const ConnectionInfo& info) override {
		++requests;
		HttpResponse out;
		out.addHeader("Content-Type", "text/plain");
		if(r.path == "/boom") {
			throw std::runtime_error("handler failure");
		}
		out.body = "hello " + r.path + " body=" + std::to_string(r.body.size()) + (info.secure ? " tls" : " plain");
		return out;
	}

	bool acceptWebSocket(const HttpRequest& r, const ConnectionInfo&, HttpResponse& refusal) override {
		if(r.path == "/ws") {
			return true;
		}
		refusal.status = 404;
		refusal.body = "no such socket";
		return false;
	}

	void webSocketOpened(const std::shared_ptr<WebSocketConnection>&) override { ++opened; }

	void webSocketMessage(const std::shared_ptr<WebSocketConnection>& s, const string& text) override {
		if(text == "close") {
			s->close(ws::CloseCode::Normal, "bye");
		} else if(text == "flood") {
			// More than the queue allows, without the test reading anything.
			string chunk(1024 * 1024, 'x');
			for(int i = 0; i < 40 && s->send(chunk); ++i) { }
		} else {
			s->send("echo:" + text);
		}
	}

	void webSocketClosed(const std::shared_ptr<WebSocketConnection>&) override { ++closed; }
};

// A client socket, plain or TLS, with blocking helpers that give up after a time limit.
struct WebClient {
	std::unique_ptr<Socket> sock;
	string buf;
	bool eof = false;

	bool open(const string& port, bool tls) {
		if(tls) {
			sock.reset(new SSLSocket(CryptoManager::SSL_CLIENT, true, "", ""));
		} else {
			sock.reset(new Socket(Socket::TYPE_TCP));
		}
		sock->setV4only(true);
		sock->connect("127.0.0.1", port, "");
		const auto deadline = clock_type::now() + std::chrono::seconds(10);
		while(clock_type::now() < deadline) {
			if(sock->waitConnected(50)) {
				return true;
			}
		}
		return false;
	}

	void write(const string& data) {
		size_t done = 0;
		const auto deadline = clock_type::now() + std::chrono::seconds(10);
		while(done < data.size() && clock_type::now() < deadline) {
			if(!sock->wait(50, false, true).second) {
				continue;
			}
			const int n = sock->write(data.data() + done, static_cast<int>(data.size() - done));
			if(n > 0) {
				done += static_cast<size_t>(n);
			}
		}
		ASSERT_EQ(data.size(), done);
	}

	// Read what is there for up to `ms`; false once the peer has closed the connection.
	bool pump(int ms) {
		if(eof) {
			return false;
		}
		try {
			if(!sock->wait(ms, true, false).first) {
				return true;
			}
			char tmp[16384];
			const int n = sock->read(tmp, sizeof(tmp));
			if(n == 0) {
				eof = true;
				return false;
			}
			if(n > 0) {
				buf.append(tmp, static_cast<size_t>(n));
			}
		} catch(const SocketException&) {
			eof = true;
			return false;
		}
		return true;
	}

	bool waitFor(const std::function<bool ()>& done, int ms) {
		const auto deadline = clock_type::now() + std::chrono::milliseconds(ms);
		while(!done()) {
			if(clock_type::now() > deadline) {
				return false;
			}
			if(!pump(25) && !done()) {
				return false;
			}
		}
		return true;
	}

	// One complete HTTP response (headers and Content-Length body) taken out of the buffer.
	bool readResponse(string& head, string& body, int ms = 5000) {
		if(!waitFor([&] { return buf.find("\r\n\r\n") != string::npos; }, ms)) {
			return false;
		}
		const auto end = buf.find("\r\n\r\n") + 4;
		head = buf.substr(0, end);
		size_t length = 0;
		auto p = head.find("Content-Length: ");
		if(p != string::npos) {
			length = static_cast<size_t>(std::stoul(head.substr(p + 16)));
		}
		if(!waitFor([&] { return buf.size() >= end + length; }, ms)) {
			return false;
		}
		body = buf.substr(end, length);
		buf.erase(0, end + length);
		return true;
	}

	struct Frame {
		uint8_t op = 0;
		string payload;
	};

	bool readFrame(Frame& f, int ms = 5000) {
		size_t headerLen = 0, len = 0;
		const auto have = [&] {
			if(buf.size() < 2) {
				return false;
			}
			len = static_cast<uint8_t>(buf[1]) & 0x7f;
			headerLen = 2;
			if(len == 126) {
				if(buf.size() < 4) {
					return false;
				}
				len = (static_cast<uint8_t>(buf[2]) << 8) | static_cast<uint8_t>(buf[3]);
				headerLen = 4;
			} else if(len == 127) {
				if(buf.size() < 10) {
					return false;
				}
				len = 0;
				for(int i = 0; i < 8; ++i) {
					len = (len << 8) | static_cast<uint8_t>(buf[2 + i]);
				}
				headerLen = 10;
			}
			return buf.size() >= headerLen + len;
		};
		if(!waitFor(have, ms)) {
			return false;
		}
		f.op = static_cast<uint8_t>(buf[0]) & 0x0f;
		f.payload = buf.substr(headerLen, len);
		buf.erase(0, headerLen + len);
		return true;
	}

	void writeFrame(uint8_t op, const string& payload) {
		string out;
		out += static_cast<char>(0x80 | op);
		if(payload.size() < 126) {
			out += static_cast<char>(0x80 | payload.size());
		} else if(payload.size() < 65536) {
			out += static_cast<char>(0x80 | 126);
			out += static_cast<char>(payload.size() >> 8);
			out += static_cast<char>(payload.size() & 0xff);
		} else {
			out += static_cast<char>(0x80 | 127);
			for(int i = 7; i >= 0; --i) {
				out += static_cast<char>((static_cast<uint64_t>(payload.size()) >> (8 * i)) & 0xff);
			}
		}
		const char mask[4] = { 0x12, 0x34, 0x56, 0x78 };
		out.append(mask, 4);
		for(size_t i = 0; i < payload.size(); ++i) {
			out += static_cast<char>(payload[i] ^ mask[i % 4]);
		}
		write(out);
	}

	bool upgrade(const string& path = "/ws") {
		write("GET " + path + " HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
			"Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
		string head, body;
		if(!readResponse(head, body)) {
			return false;
		}
		return head.compare(0, 12, "HTTP/1.1 101") == 0 &&
			head.find("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != string::npos;
	}
};

} // namespace

class webserver : public ::testing::Test {
protected:
	std::filesystem::path base;
	TestHandler handler;
	std::unique_ptr<WebTlsContext> tls;

	void SetUp() override {
		WSADATA data {};
		ASSERT_EQ(0, WSAStartup(MAKEWORD(2, 2), &data));
		base = std::filesystem::current_path() / "build" / ("dcpp-webserver-" + std::to_string(GetCurrentProcessId()));
		std::filesystem::remove_all(base);
		std::filesystem::create_directories(base);
		Util::PathsMap paths;
		for(int path = 0; path < Util::PATH_LAST; ++path) {
			paths[static_cast<Util::Paths>(path)] = base.u8string() + PATH_SEPARATOR;
		}
		Util::initialize(paths);
		SettingsManager::newInstance();
		LogManager::newInstance();
		TimerManager::newInstance();
		ClientManager::newInstance();
		CryptoManager::newInstance();
		SettingsManager::getInstance()->set(SettingsManager::TLS_CERTIFICATE_FILE, (base / "local.crt").u8string());
		SettingsManager::getInstance()->set(SettingsManager::TLS_PRIVATE_KEY_FILE, (base / "local.key").u8string());
		CryptoManager::getInstance()->loadCertificates();
		ASSERT_TRUE(CryptoManager::getInstance()->TLSOk());
	}

	void TearDown() override {
		tls.reset();
		CryptoManager::deleteInstance();
		ClientManager::deleteInstance();
		TimerManager::getInstance()->shutdown();
		TimerManager::deleteInstance();
		LogManager::deleteInstance();
		SettingsManager::deleteInstance();
		WSACleanup();
		std::filesystem::remove_all(base);
	}

	string listenPlain(WebServer& server) { return server.listen("127.0.0.1", "0", nullptr); }

	string listenTls(WebServer& server) {
		tls = WebTlsContext::create("", "", (base / "web").u8string() + PATH_SEPARATOR);
		return server.listen("127.0.0.1", "0", tls->get());
	}

	static bool waitUntil(const std::function<bool ()>& f, int ms = 5000) {
		const auto deadline = clock_type::now() + std::chrono::milliseconds(ms);
		while(!f()) {
			if(clock_type::now() > deadline) {
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return true;
	}
};

TEST_F(webserver, bind_address_forms) {
	string a4, a6;
	bool v4 = false;
	WebServer::parseBindAddress("", a4, a6, v4);
	EXPECT_EQ("", a4); EXPECT_EQ("", a6); EXPECT_FALSE(v4);
	WebServer::parseBindAddress("localhost", a4, a6, v4);
	EXPECT_EQ("127.0.0.1", a4); EXPECT_EQ("::1", a6); EXPECT_FALSE(v4);
	WebServer::parseBindAddress("192.168.1.5", a4, a6, v4);
	EXPECT_EQ("192.168.1.5", a4); EXPECT_EQ("", a6); EXPECT_TRUE(v4);
	WebServer::parseBindAddress("fe80::1", a4, a6, v4);
	EXPECT_EQ("127.0.0.1", a4); EXPECT_EQ("fe80::1", a6); EXPECT_FALSE(v4);
	EXPECT_THROW(WebServer::parseBindAddress("example.com", a4, a6, v4), std::invalid_argument);
	EXPECT_THROW(WebServer::parseBindAddress("1.2.3", a4, a6, v4), std::invalid_argument);
	EXPECT_THROW(WebServer::parseBindAddress("1.2.3.4:80", a4, a6, v4), std::invalid_argument);
}

TEST_F(webserver, task_pool_runs_survives_exceptions_and_stops) {
	TaskPool pool;
	EXPECT_FALSE(pool.post([] { }));
	pool.start(3);
	std::atomic<int> ran { 0 };
	pool.post([] { throw std::runtime_error("ignored"); });
	for(int i = 0; i < 100; ++i) {
		EXPECT_TRUE(pool.post([&] { ++ran; }));
	}
	EXPECT_TRUE(waitUntil([&] { return ran == 100; }));
	pool.stop();
	EXPECT_FALSE(pool.running());
	EXPECT_FALSE(pool.post([] { }));
	pool.stop();
	pool.start(1);
	EXPECT_TRUE(pool.post([&] { ++ran; }));
	EXPECT_TRUE(waitUntil([&] { return ran == 101; }));
}

TEST_F(webserver, generated_certificate_is_reused_and_checked) {
	const auto dir = (base / "certs").u8string() + PATH_SEPARATOR;
	auto first = WebTlsContext::create("", "", dir);
	ASSERT_TRUE(first);
	EXPECT_TRUE(first->isGenerated());
	EXPECT_FALSE(first->fingerprint().empty());
	EXPECT_GT(WebTlsContext::daysLeft(first->getCertPath()), 300);

	const auto fingerprint = first->fingerprint();
	first.reset();
	auto second = WebTlsContext::create("", "", dir);
	EXPECT_EQ(fingerprint, second->fingerprint());

	// A configured file that can't be used is an error and never silently replaced.
	EXPECT_THROW(WebTlsContext::create((base / "missing.crt").u8string(), (base / "missing.key").u8string(), dir), WebTlsException);

	// A key that doesn't belong to the certificate.
	const auto otherCert = (base / "other.crt").u8string();
	const auto otherKey = (base / "other.key").u8string();
	WebTlsContext::generate(otherCert, otherKey);
	EXPECT_TRUE(WebTlsContext::keyMatches(otherCert, otherKey));
	EXPECT_FALSE(WebTlsContext::keyMatches(second->getCertPath(), otherKey));
	EXPECT_THROW(WebTlsContext::create(second->getCertPath(), otherKey, dir), WebTlsException);
	EXPECT_LT(WebTlsContext::daysLeft((base / "nothing").u8string()), -1000);
}

TEST_F(webserver, http_keep_alive_and_head) {
	WebServer server(handler);
	const auto port = listenPlain(server);
	WebClient c;
	ASSERT_TRUE(c.open(port, false));

	c.write("GET /one HTTP/1.1\r\nHost: x\r\n\r\nGET /two HTTP/1.1\r\nHost: x\r\n\r\n");
	string head, body;
	ASSERT_TRUE(c.readResponse(head, body));
	EXPECT_EQ(0u, head.find("HTTP/1.1 200 OK"));
	EXPECT_EQ("hello /one body=0 plain", body);
	ASSERT_TRUE(c.readResponse(head, body));
	EXPECT_EQ("hello /two body=0 plain", body);

	c.write("POST /three HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n\r\nabcde");
	ASSERT_TRUE(c.readResponse(head, body));
	EXPECT_EQ("hello /three body=5 plain", body);

	c.write("HEAD /four HTTP/1.1\r\nHost: x\r\n\r\n");
	ASSERT_TRUE(c.waitFor([&] { return c.buf.find("\r\n\r\n") != string::npos; }, 5000));
	EXPECT_NE(string::npos, c.buf.find("Content-Length: "));
	EXPECT_EQ(c.buf.size(), c.buf.find("\r\n\r\n") + 4);
	c.buf.clear();

	c.write("GET /five HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
	ASSERT_TRUE(c.readResponse(head, body));
	EXPECT_NE(string::npos, head.find("Connection: close"));
	EXPECT_FALSE(c.waitFor([] { return false; }, 2000));
	EXPECT_TRUE(c.eof);
}

TEST_F(webserver, http_errors_and_handler_exceptions) {
	WebServer server(handler);
	const auto port = listenPlain(server);
	string head, body;

	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		c.write("GARBAGE\r\n\r\n");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_EQ(0u, head.find("HTTP/1.1 400"));
		c.waitFor([] { return false; }, 1000);
		EXPECT_TRUE(c.eof);
	}
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		c.write("POST /x HTTP/1.1\r\nHost: x\r\nContent-Length: 5000\r\n\r\n");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_EQ(0u, head.find("HTTP/1.1 413"));
		EXPECT_EQ(0, handler.requests.load());
	}
	{
		// The limit may differ per request: this path allows a megabyte.
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		const string payload(5000, 'a');
		c.write("POST /big HTTP/1.1\r\nHost: x\r\nContent-Length: 5000\r\n\r\n" + payload);
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_EQ("hello /big body=5000 plain", body);
	}
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		c.write("GET /boom HTTP/1.1\r\nHost: x\r\n\r\n");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_EQ(0u, head.find("HTTP/1.1 500"));
		// The server is still serving.
		c.write("GET /after HTTP/1.1\r\nHost: x\r\n\r\n");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_EQ("hello /after body=0 plain", body);
	}
	{
		// API paths get JSON errors.
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		c.write("GET /api/v1/x HTTP/1.1\r\nBad Header\r\n\r\n");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_NE(string::npos, head.find("application/json"));
	}
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		c.write("POST /x HTTP/1.1\r\nHost: x\r\nExpect: 100-continue\r\nContent-Length: 4\r\n\r\n");
		ASSERT_TRUE(c.waitFor([&] { return c.buf.find("100 Continue\r\n\r\n") != string::npos; }, 5000));
		c.buf.clear();
		c.write("wxyz");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_EQ("hello /x body=4 plain", body);
	}
}

TEST_F(webserver, stalled_peers_are_dropped) {
	WebServer::Limits limits;
	limits.firstRequestTimeoutMs = 400;
	limits.headerTimeoutMs = 400;
	limits.bodyIdleTimeoutMs = 400;
	limits.keepAliveTimeoutMs = 400;
	WebServer server(handler, limits);
	const auto port = listenPlain(server);
	string head, body;

	{
		// Connects and says nothing.
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		EXPECT_FALSE(c.waitFor([] { return false; }, 3000));
		EXPECT_TRUE(c.eof);
	}
	{
		// Starts a request and never finishes the headers.
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		c.write("GET /x HTTP/1.1\r\nHost: x\r\n");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_EQ(0u, head.find("HTTP/1.1 408"));
	}
	{
		// Promises a body and stops sending it.
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		c.write("POST /x HTTP/1.1\r\nHost: x\r\nContent-Length: 10\r\n\r\nabc");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_EQ(0u, head.find("HTTP/1.1 408"));
	}
	{
		// Served one request, then idle.
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		c.write("GET /x HTTP/1.1\r\nHost: x\r\n\r\n");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_FALSE(c.waitFor([] { return false; }, 3000));
		EXPECT_TRUE(c.eof);
	}
}

TEST_F(webserver, connection_limits_per_address_and_total) {
	WebServer::Limits limits;
	limits.maxConnectionsPerIp = 3;
	limits.maxConnections = 3;
	WebServer server(handler, limits);
	const auto port = listenPlain(server);

	std::vector<std::unique_ptr<WebClient>> clients;
	for(int i = 0; i < 3; ++i) {
		clients.emplace_back(new WebClient);
		ASSERT_TRUE(clients.back()->open(port, false));
	}
	ASSERT_TRUE(waitUntil([&] { return server.connectionCount() == 3; }));

	// The fourth is accepted by the system and closed by the server at once.
	WebClient extra;
	ASSERT_TRUE(extra.open(port, false));
	EXPECT_FALSE(extra.waitFor([] { return false; }, 2000));
	EXPECT_TRUE(extra.eof);
	EXPECT_EQ(3u, server.connectionCount());

	// Room again once one goes away.
	clients.front()->sock.reset();
	clients.erase(clients.begin());
	ASSERT_TRUE(waitUntil([&] { return server.connectionCount() == 2; }));
	WebClient again;
	ASSERT_TRUE(again.open(port, false));
	again.write("GET /ok HTTP/1.1\r\nHost: x\r\n\r\n");
	string head, body;
	ASSERT_TRUE(again.readResponse(head, body));
	EXPECT_EQ("hello /ok body=0 plain", body);
}

TEST_F(webserver, websocket_echo_ping_and_close) {
	WebServer server(handler);
	const auto port = listenPlain(server);
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	ASSERT_TRUE(c.upgrade());
	ASSERT_TRUE(waitUntil([&] { return handler.opened == 1; }));

	c.writeFrame(ws::OP_TEXT, "hi");
	WebClient::Frame f;
	ASSERT_TRUE(c.readFrame(f));
	EXPECT_EQ(ws::OP_TEXT, f.op);
	EXPECT_EQ("echo:hi", f.payload);

	// Cross the length encodings: 60000 bytes needs the 16-bit length field.
	const string mid(60000, 'm');
	c.writeFrame(ws::OP_TEXT, mid);
	ASSERT_TRUE(c.readFrame(f));
	EXPECT_EQ("echo:" + mid, f.payload);

	c.writeFrame(ws::OP_PING, "are you there");
	ASSERT_TRUE(c.readFrame(f));
	EXPECT_EQ(ws::OP_PONG, f.op);
	EXPECT_EQ("are you there", f.payload);

	// The server closes on request and waits for the answer.
	c.writeFrame(ws::OP_TEXT, "close");
	ASSERT_TRUE(c.readFrame(f));
	EXPECT_EQ(ws::OP_CLOSE, f.op);
	ASSERT_GE(f.payload.size(), 2u);
	EXPECT_EQ(1000, (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]));
	c.writeFrame(ws::OP_CLOSE, f.payload.substr(0, 2));
	EXPECT_FALSE(c.waitFor([] { return false; }, 2000));
	EXPECT_TRUE(waitUntil([&] { return handler.closed == 1; }));
}

TEST_F(webserver, websocket_peer_close_and_abrupt_disconnect) {
	WebServer server(handler);
	const auto port = listenPlain(server);
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		ASSERT_TRUE(c.upgrade());
		c.writeFrame(ws::OP_CLOSE, string("\x03\xe8", 2));
		WebClient::Frame f;
		ASSERT_TRUE(c.readFrame(f));
		EXPECT_EQ(ws::OP_CLOSE, f.op);
		EXPECT_FALSE(c.waitFor([] { return false; }, 2000));
		EXPECT_TRUE(waitUntil([&] { return handler.closed == 1; }));
	}
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		ASSERT_TRUE(c.upgrade());
		ASSERT_TRUE(waitUntil([&] { return handler.opened == 2; }));
		c.sock.reset();
		EXPECT_TRUE(waitUntil([&] { return handler.closed == 2; }));
	}
	EXPECT_TRUE(waitUntil([&] { return server.connectionCount() == 0; }));
}

TEST_F(webserver, websocket_violations_and_refusals) {
	WebServer server(handler);
	const auto port = listenPlain(server);
	string head, body;
	WebClient::Frame f;

	{
		// An unmasked frame from a client is a protocol error: close 1002.
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		ASSERT_TRUE(c.upgrade());
		c.write(string("\x81\x02hi", 4));
		ASSERT_TRUE(c.readFrame(f));
		EXPECT_EQ(ws::OP_CLOSE, f.op);
		EXPECT_EQ(1002, (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]));
	}
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		ASSERT_TRUE(c.upgrade());
		c.writeFrame(ws::OP_BINARY, "x");
		ASSERT_TRUE(c.readFrame(f));
		EXPECT_EQ(ws::OP_CLOSE, f.op);
		EXPECT_EQ(1003, (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]));
	}
	{
		// The application can turn an upgrade down.
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		EXPECT_FALSE(c.upgrade("/nope"));
	}
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		c.write("GET /ws HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
			"Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 8\r\n\r\n");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_EQ(0u, head.find("HTTP/1.1 426"));
		EXPECT_NE(string::npos, head.find("Sec-WebSocket-Version: 13"));
	}
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		c.write("GET /ws HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
			"Sec-WebSocket-Key: short\r\nSec-WebSocket-Version: 13\r\n\r\n");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_EQ(0u, head.find("HTTP/1.1 400"));
	}
	{
		// A message above the limit is refused before it is read.
		WebServer::Limits limits;
		limits.maxWebSocketMessage = 1000;
		WebServer small(handler, limits);
		const auto smallPort = listenPlain(small);
		WebClient c;
		ASSERT_TRUE(c.open(smallPort, false));
		ASSERT_TRUE(c.upgrade());
		c.writeFrame(ws::OP_TEXT, string(5000, 'a'));
		ASSERT_TRUE(c.readFrame(f));
		EXPECT_EQ(ws::OP_CLOSE, f.op);
		EXPECT_EQ(1009, (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]));
	}
}

TEST_F(webserver, websocket_heartbeat) {
	WebServer::Limits limits;
	limits.pingIntervalMs = 200;
	limits.pongTimeoutMs = 400;
	limits.closeTimeoutMs = 300;
	WebServer server(handler, limits);
	const auto port = listenPlain(server);
	WebClient::Frame f;

	{
		// A peer that answers pings stays connected.
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		ASSERT_TRUE(c.upgrade());
		for(int i = 0; i < 3; ++i) {
			ASSERT_TRUE(c.readFrame(f, 3000));
			ASSERT_EQ(ws::OP_PING, f.op);
			c.writeFrame(ws::OP_PONG, f.payload);
		}
		c.writeFrame(ws::OP_TEXT, "still here");
		ASSERT_TRUE(c.readFrame(f, 3000));
		EXPECT_EQ("echo:still here", f.payload);
	}
	{
		// One that doesn't is closed.
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		ASSERT_TRUE(c.upgrade());
		ASSERT_TRUE(c.readFrame(f, 3000));
		EXPECT_EQ(ws::OP_PING, f.op);
		ASSERT_TRUE(c.readFrame(f, 3000));
		EXPECT_EQ(ws::OP_CLOSE, f.op);
		EXPECT_FALSE(c.waitFor([] { return false; }, 2000));
		EXPECT_TRUE(c.eof);
	}
}

TEST_F(webserver, slow_websocket_reader_is_dropped_instead_of_buffered) {
	WebServer server(handler);
	const auto port = listenPlain(server);
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	ASSERT_TRUE(c.upgrade());
	ASSERT_TRUE(waitUntil([&] { return handler.opened == 1; }));
	const auto closedBefore = handler.closed.load();
	c.writeFrame(ws::OP_TEXT, "flood");
	// Nothing is read here; the server must give up on the socket by itself.
	EXPECT_TRUE(waitUntil([&] { return handler.closed > closedBefore; }, 15000));
}

TEST_F(webserver, stop_closes_everything_quickly_and_the_port_is_freed) {
	WebServer::Limits limits;
	limits.closeTimeoutMs = 500;
	auto server = std::make_unique<WebServer>(handler, limits);
	const auto port = listenPlain(*server);

	WebClient socketClient, idleClient, requestClient;
	ASSERT_TRUE(socketClient.open(port, false));
	ASSERT_TRUE(socketClient.upgrade());
	ASSERT_TRUE(idleClient.open(port, false));
	ASSERT_TRUE(requestClient.open(port, false));
	requestClient.write("GET /half HTTP/1.1\r\nHost: x\r\n");
	ASSERT_TRUE(waitUntil([&] { return server->connectionCount() == 3; }));

	const auto start = clock_type::now();
	server->stop();
	const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(clock_type::now() - start).count();
	EXPECT_LT(took, 2500);
	EXPECT_EQ(0u, server->connectionCount());
	EXPECT_FALSE(server->isListening());
	EXPECT_EQ(1, handler.closed.load());

	WebClient::Frame f;
	ASSERT_TRUE(socketClient.readFrame(f));
	EXPECT_EQ(ws::OP_CLOSE, f.op);
	EXPECT_EQ(1001, (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]));

	// Stopping twice is fine, and the port can be bound again.
	server->stop();
	server.reset();
	WebServer again(handler);
	EXPECT_EQ(port, again.listen("127.0.0.1", port, nullptr));
}

TEST_F(webserver, tls_http_and_websocket) {
	WebServer server(handler);
	const auto port = listenTls(server);
	string head, body;

	{
		WebClient c;
		ASSERT_TRUE(c.open(port, true));
		c.write("GET /secure HTTP/1.1\r\nHost: x\r\n\r\n");
		ASSERT_TRUE(c.readResponse(head, body));
		EXPECT_EQ("hello /secure body=0 tls", body);
		EXPECT_TRUE(c.sock->isSecure());
	}
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, true));
		ASSERT_TRUE(c.upgrade());
		c.writeFrame(ws::OP_TEXT, "over tls");
		WebClient::Frame f;
		ASSERT_TRUE(c.readFrame(f));
		EXPECT_EQ("echo:over tls", f.payload);
		const string big(100000, 'z');
		c.writeFrame(ws::OP_TEXT, big);
		ASSERT_TRUE(c.readFrame(f));
		EXPECT_EQ("echo:" + big, f.payload);
	}
	{
		// A plain client on the TLS port gets nowhere and doesn't hold a thread for long.
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		c.write("GET / HTTP/1.1\r\nHost: x\r\n\r\n");
		EXPECT_FALSE(c.waitFor([&] { return c.buf.find("HTTP/1.1 200") != string::npos; }, 1500));
	}
	EXPECT_EQ(0, handler.requests.load() - 1);
}

TEST_F(webserver, tls_handshake_that_never_finishes_times_out) {
	WebServer::Limits limits;
	limits.tlsHandshakeTimeoutMs = 400;
	WebServer server(handler, limits);
	const auto port = listenTls(server);
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	EXPECT_FALSE(c.waitFor([] { return false; }, 3000));
	EXPECT_TRUE(c.eof);
	EXPECT_TRUE(waitUntil([&] { return server.connectionCount() == 0; }));
}

#endif
