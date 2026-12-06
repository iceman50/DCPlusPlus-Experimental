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

// The web API over real loopback connections: logging in, permissions, sessions, WebSocket events,
// users, settings and the file server.
#include "testbase.h"

#ifdef _WIN32

#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

#include <dcpp/core/crypto/CryptoManager.h>
#include <dcpp/core/io/File.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/Modules.h>
#include <dcpp/web/server/WebEncoding.h>
#include <dcpp/web/server/WebSocketCodec.h>

#include "webtestclient.h"

using namespace dcpp;
using namespace dcpp::web;
using webtest::WebClient;
using webtest::clock_type;

namespace {

struct Reply {
	int status = 0;
	string head;
	string raw;
	json body;
};

}

class webapi : public ::testing::Test {
protected:
	std::filesystem::path base;
	string port;

	void SetUp() override {
		WSADATA data {};
		ASSERT_EQ(0, WSAStartup(MAKEWORD(2, 2), &data));
		base = std::filesystem::current_path() / "build" / ("dcpp-webapi-" + std::to_string(GetCurrentProcessId()));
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

		WebServerManager::newInstance();
		manager().setConfigDir((base / "config").u8string());
		registerModules(manager());
		addUser("admin", "secret-password", { "admin" });
	}

	void TearDown() override {
		WebServerManager::getInstance()->stop();
		WebServerManager::deleteInstance();
		CryptoManager::deleteInstance();
		ClientManager::deleteInstance();
		TimerManager::getInstance()->shutdown();
		TimerManager::deleteInstance();
		LogManager::deleteInstance();
		SettingsManager::deleteInstance();
		WSACleanup();
		std::filesystem::remove_all(base);
	}

	static WebServerManager& manager() { return *WebServerManager::getInstance(); }

	WebUserPtr addUser(const string& name, const string& password, const std::vector<string>& permissions) {
		auto user = std::make_shared<WebUser>(name);
		user->setPassword(password);
		user->setPermissions(permissions);
		EXPECT_TRUE(manager().getUserManager().addUser(user));
		return user;
	}

	// Start the server on a free loopback port; the plain port is "port", TLS (when asked for) is tlsPort.
	string tlsPort;
	void startServer(bool withTls = false) {
		std::mt19937 rng(static_cast<unsigned>(GetCurrentProcessId()) * 7919u);
		for(int attempt = 0; attempt < 30; ++attempt) {
			const int p = 20000 + static_cast<int>(rng() % 30000);
			auto& s = manager().getSettings();
			s.setValue(s.get(WebServerSettings::PLAIN_PORT), p);
			s.setValue(s.get(WebServerSettings::PLAIN_BIND), "127.0.0.1");
			s.setValue(s.get(WebServerSettings::TLS_PORT), withTls ? p + 1 : 0);
			s.setValue(s.get(WebServerSettings::TLS_BIND), "127.0.0.1");
			if(manager().start()) {
				port = manager().getPlainPort();
				tlsPort = manager().getTlsPort();
				return;
			}
			manager().stop();
		}
		FAIL() << "No free port found for the web server";
	}

	static Reply http(WebClient& c, const string& method, const string& path, const string& body = string(), const string& headers = string()) {
		string request = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n" + headers;
		if(!body.empty() || method == "POST" || method == "PUT" || method == "PATCH") {
			request += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
		}
		request += "\r\n" + body;
		c.write(request);

		Reply r;
		string text;
		EXPECT_TRUE(c.readResponse(r.head, text));
		r.status = r.head.size() > 12 ? std::stoi(r.head.substr(9, 3)) : 0;
		r.raw = text;
		if(!text.empty() && r.head.find("application/json") != string::npos) {
			r.body = json::parse(text, nullptr, false);
		}
		return r;
	}

	static string bearer(const string& token) { return "Authorization: Bearer " + token + "\r\n"; }

	// A new connection, logged in with the password; returns the login response.
	Reply login(WebClient& c, const string& user = "admin", const string& password = "secret-password") {
		return http(c, "POST", "/api/v1/sessions/authorize", json({ { "username", user }, { "password", password } }).dump());
	}

	string token(const string& user = "admin", const string& password = "secret-password") {
		WebClient c;
		EXPECT_TRUE(c.open(port, false));
		auto r = login(c, user, password);
		EXPECT_EQ(200, r.status);
		return r.body.value("auth_token", string());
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

	// One WebSocket message out, and the next JSON message in.
	static void wsSend(WebClient& c, const json& message) { c.writeFrame(ws::OP_TEXT, message.dump()); }
	static json wsRead(WebClient& c, int ms = 5000) {
		WebClient::Frame f;
		while(c.readFrame(f, ms)) {
			if(f.op == ws::OP_TEXT) {
				return json::parse(f.payload, nullptr, false);
			}
			if(f.op == ws::OP_PING) {
				c.writeFrame(ws::OP_PONG, f.payload);
			}
		}
		return json();
	}
};

TEST_F(webapi, server_needs_an_administrator) {
	manager().getUserManager().removeUser("admin");
	manager().getSettings().setValue(manager().getSettings().get(WebServerSettings::PLAIN_PORT), 20999);
	EXPECT_FALSE(manager().start());
	EXPECT_FALSE(manager().isRunning());

	addUser("viewer", "pw12345", { "queue_view" });
	EXPECT_FALSE(manager().start());
}

TEST_F(webapi, login_and_session_lifecycle) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));

	// Nothing but the login calls works without a session.
	auto r = http(c, "GET", "/api/v1/system/system_info");
	EXPECT_EQ(401, r.status);
	EXPECT_EQ("Not authorized", r.body["message"]);

	r = login(c, "admin", "wrong");
	EXPECT_EQ(401, r.status);
	EXPECT_EQ("Invalid username or password", r.body["message"]);
	r = login(c, "nobody", "secret-password");
	EXPECT_EQ(401, r.status);
	EXPECT_EQ("Invalid username or password", r.body["message"]);

	r = login(c);
	ASSERT_EQ(200, r.status);
	EXPECT_EQ("Bearer", r.body["token_type"]);
	EXPECT_TRUE(r.body["session_id"].is_number());
	EXPECT_EQ(36u, r.body["auth_token"].get<string>().size());
	EXPECT_FALSE(r.body["refresh_token"].get<string>().empty());
	EXPECT_EQ("admin", r.body["user"]["username"]);
	EXPECT_EQ(json::array({ "admin" }), r.body["user"]["permissions"]);
	EXPECT_EQ(1, r.body["system_info"]["api_version"]);
	EXPECT_EQ(10, r.body["system_info"]["api_feature_level"]);
	EXPECT_EQ("win32", r.body["system_info"]["platform"]);
	EXPECT_EQ(false, r.body["wizard_pending"]);
	const string auth = r.body["auth_token"];

	r = http(c, "GET", "/api/v1/sessions/self", "", bearer(auth));
	EXPECT_EQ(200, r.status);
	EXPECT_EQ("plain", r.body["type"]);
	EXPECT_EQ("admin", r.body["user"]["username"]);

	// A session that exists can't log in again.
	r = http(c, "POST", "/api/v1/sessions/authorize", "{}", bearer(auth));
	EXPECT_EQ(412, r.status);

	r = http(c, "GET", "/api/v1/system/system_info", "", bearer("not-a-token"));
	EXPECT_EQ(401, r.status);

	r = http(c, "DELETE", "/api/v1/sessions/self", "", bearer(auth));
	EXPECT_EQ(204, r.status);
	r = http(c, "GET", "/api/v1/sessions/self", "", bearer(auth));
	EXPECT_EQ(401, r.status);
}

TEST_F(webapi, errors_are_json_with_the_airdcpp_shape) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));

	auto r = http(c, "POST", "/api/v1/sessions/authorize", "{}");
	EXPECT_EQ(422, r.status);
	EXPECT_EQ("username", r.body["field"]);
	EXPECT_EQ("missing_field", r.body["code"]);
	EXPECT_TRUE(r.body.contains("message"));

	r = http(c, "POST", "/api/v1/sessions/authorize", json({ { "grant_type", "magic" } }).dump());
	EXPECT_EQ(422, r.status);
	EXPECT_EQ("grant_type", r.body["field"]);
	EXPECT_EQ("invalid", r.body["code"]);

	r = http(c, "POST", "/api/v1/sessions/authorize", "{not json");
	EXPECT_EQ(400, r.status);
	EXPECT_NE(string::npos, r.body["message"].get<string>().find("Failed to parse JSON"));

	r = http(c, "GET", "/api/v2/system/system_info");
	EXPECT_EQ(412, r.status);

	r = http(c, "GET", "/api/v1/sessions/authorize");
	EXPECT_EQ(400, r.status);

	auto t = token();
	r = http(c, "GET", "/api/v1/nosuchmodule/x", "", bearer(t));
	EXPECT_EQ(404, r.status);
	EXPECT_EQ("Section not found", r.body["message"]);

	r = http(c, "GET", "/api/v1/system/nosuchpath", "", bearer(t));
	EXPECT_EQ(400, r.status);
	EXPECT_NE(string::npos, r.body["message"].get<string>().find("doesn't match any method"));

	r = http(c, "DELETE", "/api/v1/system/stats", "", bearer(t));
	EXPECT_EQ(405, r.status);

	r = http(c, "GET", "/api/v1");
	EXPECT_EQ(400, r.status);
}

TEST_F(webapi, basic_authentication_and_x_authorization) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));

	const auto basic = "Authorization: Basic " + base64Encode("admin:secret-password") + "\r\n";
	auto r = http(c, "GET", "/api/v1/sessions/self", "", basic);
	ASSERT_EQ(200, r.status);
	EXPECT_EQ("basic_auth", r.body["type"]);
	const auto id = r.body["id"];

	// The same credentials use the same session.
	r = http(c, "GET", "/api/v1/sessions/self", "", basic);
	EXPECT_EQ(id, r.body["id"]);

	// Such a session can't be logged out.
	r = http(c, "DELETE", "/api/v1/sessions/self", "", basic);
	EXPECT_EQ(400, r.status);

	r = http(c, "GET", "/api/v1/system/stats", "", "Authorization: Basic " + base64Encode("admin:wrong") + "\r\n");
	EXPECT_EQ(401, r.status);
	r = http(c, "GET", "/api/v1/system/stats", "", "Authorization: Basic !!!\r\n");
	EXPECT_EQ(401, r.status);
	r = http(c, "GET", "/api/v1/system/stats", "", "Authorization: Basic " + base64Encode("nocolon") + "\r\n");
	EXPECT_EQ(401, r.status);

	// X-Authorization wins over Authorization.
	auto t = token();
	r = http(c, "GET", "/api/v1/sessions/self", "", "Authorization: Bearer bad\r\nX-Authorization: Bearer " + t + "\r\n");
	EXPECT_EQ(200, r.status);

	// The internal key of a basic session is not a token anyone can present.
	r = http(c, "GET", "/api/v1/sessions/self", "", "Authorization: Bearer basic:abcdef\r\n");
	EXPECT_EQ(401, r.status);
}

TEST_F(webapi, permissions_are_checked_per_handler) {
	addUser("viewer", "viewer-pw", { "queue_view" });
	addUser("nothing", "nothing-pw", {});
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));

	const auto viewer = token("viewer", "viewer-pw");
	auto r = http(c, "GET", "/api/v1/web_users", "", bearer(viewer));
	EXPECT_EQ(403, r.status);
	EXPECT_NE(string::npos, r.body["message"].get<string>().find("admin"));

	// Needs no permission.
	r = http(c, "GET", "/api/v1/system/system_info", "", bearer(viewer));
	EXPECT_EQ(200, r.status);

	r = http(c, "POST", "/api/v1/settings/definitions", json({ { "keys", { "web_plain_port" } } }).dump(), bearer(viewer));
	EXPECT_EQ(403, r.status);
	EXPECT_NE(string::npos, r.body["message"].get<string>().find("settings_view"));

	const auto nothing = token("nothing", "nothing-pw");
	r = http(c, "GET", "/api/v1/sessions", "", bearer(nothing));
	EXPECT_EQ(403, r.status);

	const auto admin = token();
	r = http(c, "GET", "/api/v1/sessions", "", bearer(admin));
	ASSERT_EQ(200, r.status);
	EXPECT_EQ(3u, r.body.size());
}

TEST_F(webapi, refresh_tokens_work_once) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));

	auto r = login(c);
	ASSERT_EQ(200, r.status);
	const string refresh = r.body["refresh_token"];

	r = http(c, "POST", "/api/v1/sessions/authorize", json({ { "grant_type", "refresh_token" }, { "refresh_token", refresh } }).dump());
	ASSERT_EQ(200, r.status);
	EXPECT_NE(refresh, r.body["refresh_token"].get<string>());
	EXPECT_EQ(36u, r.body["auth_token"].get<string>().size());

	r = http(c, "POST", "/api/v1/sessions/authorize", json({ { "grant_type", "refresh_token" }, { "refresh_token", refresh } }).dump());
	EXPECT_EQ(400, r.status);
	EXPECT_EQ("Invalid refresh token", r.body["message"]);
}

TEST_F(webapi, repeated_failures_lock_the_address_out) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));

	for(int i = 0; i < WebUserManager::authFloodCount; ++i) {
		EXPECT_EQ(401, login(c, "admin", "wrong" + std::to_string(i)).status);
	}

	// Even the right password is refused now.
	auto r = login(c);
	EXPECT_EQ(401, r.status);
	EXPECT_NE(string::npos, r.body["message"].get<string>().find("Too many"));
}

TEST_F(webapi, passwords_and_tokens_are_not_stored_in_the_clear) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	auto r = login(c);
	ASSERT_EQ(200, r.status);
	const string refresh = r.body["refresh_token"];
	const string auth = r.body["auth_token"];

	manager().getUserManager().setDirty();
	manager().save();

	std::ifstream in((base / "config" / "web-users.json").string(), std::ios::binary);
	std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	ASSERT_FALSE(text.empty());
	EXPECT_EQ(string::npos, text.find("secret-password"));
	EXPECT_EQ(string::npos, text.find(refresh));
	EXPECT_EQ(string::npos, text.find(auth));
	EXPECT_NE(string::npos, text.find("pbkdf2-sha256$"));

	// A fresh manager reads the users and the refresh token back.
	manager().stop();
	WebServerManager::deleteInstance();
	WebServerManager::newInstance();
	manager().setConfigDir((base / "config").u8string());
	registerModules(manager());
	manager().load();
	ASSERT_TRUE(manager().getUserManager().getUser("admin"));
	EXPECT_TRUE(manager().getUserManager().getUser("admin")->matchPassword("secret-password"));
	EXPECT_FALSE(manager().getUserManager().getUser("admin")->matchPassword("secret-passwordx"));

	startServer();
	WebClient c2;
	ASSERT_TRUE(c2.open(port, false));
	r = http(c2, "POST", "/api/v1/sessions/authorize", json({ { "grant_type", "refresh_token" }, { "refresh_token", refresh } }).dump());
	EXPECT_EQ(200, r.status);
}

TEST_F(webapi, origin_of_another_site_is_refused) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));

	auto r = http(c, "POST", "/api/v1/sessions/authorize", json({ { "username", "admin" }, { "password", "secret-password" } }).dump(),
		"Origin: http://evil.example\r\n");
	EXPECT_EQ(403, r.status);

	r = http(c, "POST", "/api/v1/sessions/authorize", json({ { "username", "admin" }, { "password", "secret-password" } }).dump(),
		"Origin: http://127.0.0.1\r\n");
	EXPECT_EQ(200, r.status);

	WebClient s;
	ASSERT_TRUE(s.open(port, false));
	s.write("GET /api/v1/ HTTP/1.1\r\nHost: 127.0.0.1\r\nOrigin: http://evil.example\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
		"Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
	string head, body;
	ASSERT_TRUE(s.readResponse(head, body));
	EXPECT_EQ(0u, head.find("HTTP/1.1 403"));
}

TEST_F(webapi, web_user_management) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	const auto admin = token();

	auto r = http(c, "POST", "/api/v1/web_users", json({ { "username", "bob" }, { "password", "bob-password" }, { "permissions", { "queue_view", "queue_edit", "bogus" } } }).dump(), bearer(admin));
	ASSERT_EQ(200, r.status);
	EXPECT_EQ("bob", r.body["username"]);
	EXPECT_EQ(json::array({ "queue_view", "queue_edit" }), r.body["permissions"]);
	EXPECT_EQ(0, r.body["active_sessions"]);

	r = http(c, "POST", "/api/v1/web_users", json({ { "username", "bob" }, { "password", "x" } }).dump(), bearer(admin));
	EXPECT_EQ(422, r.status);
	EXPECT_EQ("already_exists", r.body["code"]);

	r = http(c, "POST", "/api/v1/web_users", json({ { "username", "bad name!" }, { "password", "x" } }).dump(), bearer(admin));
	EXPECT_EQ(422, r.status);
	EXPECT_EQ("username", r.body["field"]);

	r = http(c, "POST", "/api/v1/web_users", json({ { "username", "nopw" } }).dump(), bearer(admin));
	EXPECT_EQ(422, r.status);
	EXPECT_EQ("password", r.body["field"]);

	// Bob can log in, and loses his sessions when an administrator changes his password.
	const auto bobToken = token("bob", "bob-password");
	r = http(c, "GET", "/api/v1/sessions/self", "", bearer(bobToken));
	EXPECT_EQ(200, r.status);
	r = http(c, "GET", "/api/v1/web_users/bob", "", bearer(admin));
	EXPECT_EQ(1, r.body["active_sessions"]);

	r = http(c, "PATCH", "/api/v1/web_users/bob", json({ { "password", "new-password" } }).dump(), bearer(admin));
	EXPECT_EQ(200, r.status);
	r = http(c, "GET", "/api/v1/sessions/self", "", bearer(bobToken));
	EXPECT_EQ(401, r.status);
	WebClient c2;
	ASSERT_TRUE(c2.open(port, false));
	EXPECT_EQ(401, login(c2, "bob", "bob-password").status);
	EXPECT_EQ(200, login(c2, "bob", "new-password").status);

	// Permissions can be cleared, and are looked up live.
	r = http(c, "PATCH", "/api/v1/web_users/bob", json({ { "permissions", json::array() } }).dump(), bearer(admin));
	EXPECT_EQ(200, r.status);
	EXPECT_EQ(json::array(), r.body["permissions"]);

	r = http(c, "GET", "/api/v1/web_users", "", bearer(admin));
	EXPECT_EQ(2u, r.body.size());

	r = http(c, "DELETE", "/api/v1/web_users/bob", "", bearer(admin));
	EXPECT_EQ(204, r.status);
	r = http(c, "DELETE", "/api/v1/web_users/bob", "", bearer(admin));
	EXPECT_EQ(404, r.status);
	r = http(c, "GET", "/api/v1/web_users/bob", "", bearer(admin));
	EXPECT_EQ(404, r.status);

	// The last administrator stays.
	r = http(c, "DELETE", "/api/v1/web_users/admin", "", bearer(admin));
	EXPECT_EQ(400, r.status);
	r = http(c, "PATCH", "/api/v1/web_users/admin", json({ { "permissions", { "queue_view" } } }).dump(), bearer(admin));
	EXPECT_EQ(422, r.status);
	EXPECT_EQ("permissions", r.body["field"]);
}

TEST_F(webapi, settings_api) {
	addUser("viewer", "viewer-pw", { "settings_view" });
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	const auto admin = token();

	auto r = http(c, "POST", "/api/v1/settings/get", json({ { "keys", { "web_plain_port", "web_tls_port", "web_server_threads", "ping_interval" } } }).dump(), bearer(admin));
	ASSERT_EQ(200, r.status);
	EXPECT_EQ(0, r.body["web_tls_port"].get<int>());
	EXPECT_EQ(4, r.body["web_server_threads"]);
	EXPECT_EQ(30, r.body["ping_interval"]);

	r = http(c, "POST", "/api/v1/settings/definitions", json({ { "keys", { "web_server_threads", "web_plain_bind_address", "extension_engines" } } }).dump(), bearer(admin));
	ASSERT_EQ(200, r.status);
	ASSERT_EQ(3u, r.body.size());
	EXPECT_EQ("web_server_threads", r.body[0]["key"]);
	EXPECT_EQ("number", r.body[0]["type"]);
	EXPECT_EQ(1, r.body[0]["min"]);
	EXPECT_EQ(100, r.body[0]["max"]);
	EXPECT_EQ(4, r.body[0]["default_value"]);
	EXPECT_EQ("string", r.body[1]["type"]);
	EXPECT_EQ(true, r.body[1]["optional"]);
	EXPECT_EQ("list", r.body[2]["type"]);
	EXPECT_EQ("struct", r.body[2]["item_type"]);
	EXPECT_EQ(3u, r.body[2]["definitions"].size());

	r = http(c, "POST", "/api/v1/settings/get", json({ { "keys", { "no_such_setting" } } }).dump(), bearer(admin));
	EXPECT_EQ(422, r.status);
	EXPECT_EQ("no_such_setting", r.body["field"]);

	// Values are checked against the type and limits, and nothing is changed when one is wrong.
	r = http(c, "POST", "/api/v1/settings/set", json({ { "web_server_threads", 8 }, { "ping_interval", 0 } }).dump(), bearer(admin));
	EXPECT_EQ(422, r.status);
	EXPECT_EQ("ping_interval", r.body["field"]);
	r = http(c, "POST", "/api/v1/settings/get", json({ { "keys", { "web_server_threads" } } }).dump(), bearer(admin));
	EXPECT_EQ(4, r.body["web_server_threads"]);

	r = http(c, "POST", "/api/v1/settings/set", json({ { "web_server_threads", "many" } }).dump(), bearer(admin));
	EXPECT_EQ(422, r.status);

	r = http(c, "POST", "/api/v1/settings/set", json({ { "web_server_threads", 8 }, { "default_idle_timeout", 45 } }).dump(), bearer(admin));
	EXPECT_EQ(204, r.status);
	r = http(c, "POST", "/api/v1/settings/get", json({ { "keys", { "web_server_threads", "default_idle_timeout" } } }).dump(), bearer(admin));
	EXPECT_EQ(8, r.body["web_server_threads"]);
	EXPECT_EQ(45, r.body["default_idle_timeout"]);
	EXPECT_TRUE(std::filesystem::exists(base / "config" / "web-server.json"));

	r = http(c, "POST", "/api/v1/settings/reset", json({ { "keys", { "web_server_threads" } } }).dump(), bearer(admin));
	EXPECT_EQ(204, r.status);
	r = http(c, "POST", "/api/v1/settings/get_defaults", json({ { "keys", { "web_server_threads" } } }).dump(), bearer(admin));
	EXPECT_EQ(4, r.body["web_server_threads"]);
	r = http(c, "POST", "/api/v1/settings/get", json({ { "keys", { "web_server_threads" } } }).dump(), bearer(admin));
	EXPECT_EQ(4, r.body["web_server_threads"]);

	// Reading definitions needs settings_view; changing needs settings_edit.
	const auto viewer = token("viewer", "viewer-pw");
	r = http(c, "POST", "/api/v1/settings/definitions", json({ { "keys", { "ping_interval" } } }).dump(), bearer(viewer));
	EXPECT_EQ(200, r.status);
	r = http(c, "POST", "/api/v1/settings/set", json({ { "ping_interval", 5 } }).dump(), bearer(viewer));
	EXPECT_EQ(403, r.status);
}

TEST_F(webapi, websocket_login_requests_and_events) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	ASSERT_TRUE(c.upgrade("/api/v1/"));

	// Without a session only the login calls are possible; the answer carries the callback id.
	wsSend(c, { { "method", "GET" }, { "path", "system/system_info" }, { "callback_id", 5 } });
	auto m = wsRead(c);
	EXPECT_EQ(5, m["callback_id"]);
	EXPECT_EQ(401, m["code"]);
	EXPECT_EQ("Not authorized", m["error"]["message"]);

	wsSend(c, { { "method", "POST" }, { "path", "sessions/authorize" }, { "callback_id", 6 },
		{ "data", { { "username", "admin" }, { "password", "wrong" } } } });
	m = wsRead(c);
	EXPECT_EQ(6, m["callback_id"]);
	EXPECT_EQ(401, m["code"]);

	wsSend(c, { { "method", "POST" }, { "path", "sessions/authorize" }, { "callback_id", 7 },
		{ "data", { { "username", "admin" }, { "password", "secret-password" } } } });
	m = wsRead(c);
	ASSERT_EQ(200, m["code"]);
	EXPECT_EQ(7, m["callback_id"]);
	EXPECT_EQ("admin", m["data"]["user"]["username"]);
	EXPECT_EQ(36u, m["data"]["auth_token"].get<string>().size());

	wsSend(c, { { "method", "GET" }, { "path", "/system/system_info" }, { "callback_id", 8 } });
	m = wsRead(c);
	EXPECT_EQ(200, m["code"]);
	EXPECT_EQ(1, m["data"]["api_version"]);

	// A call without a body answers with 204 and no data.
	wsSend(c, { { "method", "POST" }, { "path", "sessions/activity" }, { "callback_id", 9 } });
	m = wsRead(c);
	EXPECT_EQ(204, m["code"]);
	EXPECT_FALSE(m.contains("data"));

	// Events: subscribe, then something happens elsewhere.
	wsSend(c, { { "method", "POST" }, { "path", "web_users/listeners/web_user_added" }, { "callback_id", 10 } });
	m = wsRead(c);
	EXPECT_EQ(204, m["code"]);
	wsSend(c, { { "method", "POST" }, { "path", "web_users/listeners/no_such_event" }, { "callback_id", 11 } });
	m = wsRead(c);
	EXPECT_EQ(404, m["code"]);

	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto admin = token();
	auto r = http(h, "POST", "/api/v1/web_users", json({ { "username", "eve" }, { "password", "eve-password" } }).dump(), bearer(admin));
	ASSERT_EQ(200, r.status);

	m = wsRead(c);
	EXPECT_EQ("web_user_added", m["event"]);
	EXPECT_EQ("eve", m["data"]["username"]);
	EXPECT_FALSE(m.contains("callback_id"));

	// Unsubscribing stops them.
	wsSend(c, { { "method", "DELETE" }, { "path", "web_users/listeners/web_user_added" }, { "callback_id", 12 } });
	m = wsRead(c);
	EXPECT_EQ(204, m["code"]);
	r = http(h, "POST", "/api/v1/web_users", json({ { "username", "mallory" }, { "password", "mallory-password" } }).dump(), bearer(admin));
	ASSERT_EQ(200, r.status);
	wsSend(c, { { "method", "GET" }, { "path", "system/stats" }, { "callback_id", 13 } });
	m = wsRead(c);
	EXPECT_EQ(13, m["callback_id"]);

	// Garbage is answered, not dropped.
	c.writeFrame(ws::OP_TEXT, "not json");
	m = wsRead(c);
	EXPECT_EQ(400, m["code"]);
	wsSend(c, { { "path", "system/stats" } });
	m = wsRead(c);
	EXPECT_EQ(400, m["code"]);
}

TEST_F(webapi, websocket_can_join_a_session_made_over_http) {
	startServer();
	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	auto r = login(h);
	ASSERT_EQ(200, r.status);
	const string auth = r.body["auth_token"];

	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	ASSERT_TRUE(c.upgrade("/api/v1/"));

	wsSend(c, { { "method", "POST" }, { "path", "sessions/socket" }, { "callback_id", 1 }, { "data", { { "auth_token", "nonsense" } } } });
	auto m = wsRead(c);
	EXPECT_EQ(400, m["code"]);

	wsSend(c, { { "method", "POST" }, { "path", "sessions/socket" }, { "callback_id", 2 }, { "data", { { "auth_token", auth } } } });
	m = wsRead(c);
	ASSERT_EQ(200, m["code"]);
	EXPECT_EQ(r.body["session_id"], m["data"]["session_id"]);
	EXPECT_FALSE(m["data"].contains("refresh_token"));

	// The socket now acts as the session, and a second socket replaces it.
	wsSend(c, { { "method", "GET" }, { "path", "sessions/self" }, { "callback_id", 3 } });
	m = wsRead(c);
	EXPECT_EQ(200, m["code"]);

	WebClient c2;
	ASSERT_TRUE(c2.open(port, false));
	ASSERT_TRUE(c2.upgrade("/api/v1/"));
	wsSend(c2, { { "method", "POST" }, { "path", "sessions/socket" }, { "callback_id", 1 }, { "data", { { "auth_token", auth } } } });
	m = wsRead(c2);
	EXPECT_EQ(200, m["code"]);

	WebClient::Frame f;
	ASSERT_TRUE(c.readFrame(f));
	EXPECT_EQ(ws::OP_CLOSE, f.op);
	EXPECT_EQ(1008, (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]));
}

TEST_F(webapi, sessions_end_with_their_users_and_by_timeout) {
	startServer();
	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	addUser("temp", "temp-password", { "queue_view" });

	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	ASSERT_TRUE(c.upgrade("/api/v1/"));
	wsSend(c, { { "method", "POST" }, { "path", "sessions/authorize" }, { "callback_id", 1 },
		{ "data", { { "username", "temp" }, { "password", "temp-password" } } } });
	auto m = wsRead(c);
	ASSERT_EQ(200, m["code"]);

	// A session with a socket doesn't time out, however long it is idle.
	manager().runMaintenance(GET_TICK() + 10ull * 24 * 60 * 60 * 1000, GET_TIME());
	wsSend(c, { { "method", "GET" }, { "path", "sessions/self" }, { "callback_id", 2 } });
	m = wsRead(c);
	EXPECT_EQ(200, m["code"]);

	// A session without one does.
	const auto t = token();
	auto r = http(h, "GET", "/api/v1/sessions/self", "", bearer(t));
	EXPECT_EQ(200, r.status);
	manager().runMaintenance(GET_TICK() + 10ull * 24 * 60 * 60 * 1000, GET_TIME());
	r = http(h, "GET", "/api/v1/sessions/self", "", bearer(t));
	EXPECT_EQ(401, r.status);

	// Removing a user closes the user's socket.
	manager().getUserManager().removeUser("temp");
	WebClient::Frame f;
	ASSERT_TRUE(c.readFrame(f));
	EXPECT_EQ(ws::OP_CLOSE, f.op);
	EXPECT_EQ(1000, (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]));
}

TEST_F(webapi, a_socket_that_never_logs_in_is_closed) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	ASSERT_TRUE(c.upgrade("/api/v1/"));
	ASSERT_TRUE(waitUntil([&] { return manager().getServer().connectionCount() == 1; }));

	manager().runMaintenance(GET_TICK() + (WebServerManager::socketAuthTimeoutSeconds + 5) * 1000ull, GET_TIME());
	WebClient::Frame f;
	ASSERT_TRUE(c.readFrame(f));
	EXPECT_EQ(ws::OP_CLOSE, f.op);
	EXPECT_EQ(1008, (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]));
}

TEST_F(webapi, web_ui_files_are_served_safely) {
	const auto root = base / "web-resources";
	std::filesystem::create_directories(root / "static");
	std::ofstream(root / "index.html", std::ios::binary) << "<html>index</html>";
	std::ofstream(root / "static" / "app.js", std::ios::binary) << "0123456789";
	std::ofstream(base / "secret.txt", std::ios::binary) << "outside";
	manager().setResourcePath(root.u8string());
	startServer();

	WebClient c;
	ASSERT_TRUE(c.open(port, false));

	auto r = http(c, "GET", "/");
	EXPECT_EQ(200, r.status);
	EXPECT_EQ("<html>index</html>", r.raw);
	EXPECT_NE(string::npos, r.head.find("text/html"));
	EXPECT_NE(string::npos, r.head.find("Cache-Control: no-store"));
	EXPECT_NE(string::npos, r.head.find("X-Content-Type-Options: nosniff"));

	r = http(c, "GET", "/static/app.js");
	EXPECT_EQ(200, r.status);
	EXPECT_EQ("0123456789", r.raw);
	EXPECT_NE(string::npos, r.head.find("javascript"));

	r = http(c, "GET", "/static/app.js", "", "Range: bytes=2-4\r\n");
	EXPECT_EQ(206, r.status);
	EXPECT_EQ("234", r.raw);
	EXPECT_NE(string::npos, r.head.find("Content-Range: bytes 2-4/10"));
	r = http(c, "GET", "/static/app.js", "", "Range: bytes=-3\r\n");
	EXPECT_EQ("789", r.raw);
	r = http(c, "GET", "/static/app.js", "", "Range: bytes=5-2\r\n");
	EXPECT_EQ(200, r.status);

	// Page requests for unknown paths get the index page; other requests get 404.
	r = http(c, "GET", "/hubs/42", "", "Accept: text/html,application/xhtml+xml\r\n");
	EXPECT_EQ(200, r.status);
	EXPECT_EQ("<html>index</html>", r.raw);
	r = http(c, "GET", "/missing.js");
	EXPECT_EQ(404, r.status);

	// Nothing outside the folder, in any spelling.
	for(const char* bad : { "/../secret.txt", "/%2e%2e/secret.txt", "/static/../../secret.txt", "/..%5csecret.txt", "/static/..%2f..%2fsecret.txt",
			"/C:/Windows/win.ini", "/static/app.js::$DATA", "/con", "/NUL.txt", "/static/app.js.", "/%00", "/static%5capp.js" }) {
		r = http(c, "GET", bad, "", "Accept: text/html\r\n");
		EXPECT_NE("outside", r.raw) << bad;
		// Either refused, or the index page for a page request: never anything from outside the folder.
		EXPECT_TRUE(r.status == 400 || r.status == 404 || (r.status == 200 && r.raw == "<html>index</html>")) << bad << " -> " << r.status;
	}

	r = http(c, "POST", "/static/app.js", "{}");
	EXPECT_EQ(405, r.status);
	r = http(c, "DELETE", "/");
	EXPECT_EQ(405, r.status);

	c.write("HEAD /static/app.js HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
	ASSERT_TRUE(c.waitFor([&] { return c.buf.find("\r\n\r\n") != string::npos; }, 5000));
	EXPECT_NE(string::npos, c.buf.find("Content-Length: 10"));
	EXPECT_EQ(c.buf.size(), c.buf.find("\r\n\r\n") + 4);
}

TEST_F(webapi, missing_web_ui_is_explained) {
	manager().setResourcePath((base / "nothing-here").u8string());
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	auto r = http(c, "GET", "/");
	EXPECT_EQ(404, r.status);
	EXPECT_NE(string::npos, r.raw.find("web UI is not installed"));
}

TEST_F(webapi, tls_server_serves_the_api_and_keeps_sessions_on_their_protocol) {
	startServer(true);
	ASSERT_FALSE(tlsPort.empty());
	EXPECT_FALSE(manager().getTlsFingerprint().empty());

	WebClient t;
	ASSERT_TRUE(t.open(tlsPort, true));
	auto r = login(t);
	ASSERT_EQ(200, r.status);
	const string auth = r.body["auth_token"];

	r = http(t, "GET", "/api/v1/sessions/self", "", bearer(auth));
	EXPECT_EQ(200, r.status);
	EXPECT_EQ("secure", r.body["type"]);

	// The same token over plain HTTP is refused.
	WebClient p;
	ASSERT_TRUE(p.open(port, false));
	r = http(p, "GET", "/api/v1/sessions/self", "", bearer(auth));
	EXPECT_EQ(406, r.status);
	EXPECT_EQ("Protocol mismatch", r.body["message"]);

	WebClient s;
	ASSERT_TRUE(s.open(tlsPort, true));
	ASSERT_TRUE(s.upgrade("/api/v1/"));
	wsSend(s, { { "method", "POST" }, { "path", "sessions/socket" }, { "callback_id", 1 }, { "data", { { "auth_token", auth } } } });
	auto m = wsRead(s);
	EXPECT_EQ(200, m["code"]);

	// And a plain socket can't join a secure session.
	WebClient ps;
	ASSERT_TRUE(ps.open(port, false));
	ASSERT_TRUE(ps.upgrade("/api/v1/"));
	wsSend(ps, { { "method", "POST" }, { "path", "sessions/socket" }, { "callback_id", 1 }, { "data", { { "auth_token", auth } } } });
	m = wsRead(ps);
	EXPECT_EQ(400, m["code"]);
	EXPECT_EQ("Invalid protocol", m["error"]["message"]);
}

TEST_F(webapi, restart_keeps_working_and_stop_ends_sessions) {
	startServer();
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		ASSERT_EQ(200, login(c).status);
	}
	EXPECT_EQ(1u, manager().getUserManager().getSessions().size());

	manager().stop();
	EXPECT_FALSE(manager().isRunning());
	EXPECT_EQ(0u, manager().getUserManager().getSessions().size());

	EXPECT_TRUE(manager().start());
	WebClient c;
	ASSERT_TRUE(c.open(manager().getPlainPort(), false));
	EXPECT_EQ(200, login(c).status);
}

#endif

TEST_F(webapi, events_log_messages_counts_and_events) {
	addUser("viewer", "viewer-password", { "events_view" });
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	ASSERT_TRUE(c.upgrade("/api/v1/"));
	wsSend(c, { { "method", "POST" }, { "path", "sessions/authorize" }, { "callback_id", 1 },
		{ "data", { { "username", "admin" }, { "password", "secret-password" } } } });
	ASSERT_EQ(200, wsRead(c)["code"]);

	auto call = [&](const string& method, const string& path, const json& data = json()) {
		static int id = 100;
		json m = { { "method", method }, { "path", path }, { "callback_id", ++id } };
		if(!data.is_null()) {
			m["data"] = data;
		}
		wsSend(c, m);
		auto reply = wsRead(c);
		EXPECT_EQ(id, reply["callback_id"]);
		return reply;
	};

	EXPECT_EQ(204, call("POST", "events/listeners/event_message")["code"]);
	EXPECT_EQ(204, call("POST", "events/listeners/event_counts")["code"]);

	// Everything logged before the server started is there already, as read.
	auto counts = call("GET", "events/counts");
	ASSERT_EQ(200, counts["code"]);
	EXPECT_EQ(0, counts["data"]["unread"]["warning"]);

	// A message posted over the API comes back as an event, labeled with the poster.
	EXPECT_EQ(204, call("POST", "events", { { "text", "something happened" }, { "severity", "warning" } })["code"]);
	json message, countEvent;
	for(int i = 0; i < 2; ++i) {
		auto m = wsRead(c);
		if(m["event"] == "event_message") message = m["data"]; else if(m["event"] == "event_counts") countEvent = m["data"];
	}
	EXPECT_EQ("something happened", message["text"]);
	EXPECT_EQ("warning", message["severity"]);
	EXPECT_EQ("admin", message["label"]);
	EXPECT_FALSE(message["is_read"].get<bool>());
	EXPECT_EQ(1, countEvent["unread"]["warning"]);

	auto list = call("GET", "events/50");
	ASSERT_EQ(200, list["code"]);
	ASSERT_TRUE(list["data"].is_array());
	ASSERT_FALSE(list["data"].empty());
	EXPECT_EQ("something happened", list["data"].back()["text"]);
	// A range that doesn't fit an int is clamped, not wrapped.
	EXPECT_EQ(200, call("GET", "events/99999999999999999999")["code"]);

	// Bad input: unknown severity, missing text.
	auto bad = call("POST", "events", { { "text", "x" }, { "severity", "loud" } });
	EXPECT_EQ(422, bad["code"]);
	EXPECT_EQ("severity", bad["error"]["field"]);
	EXPECT_EQ(422, call("POST", "events", { { "severity", "info" } })["code"]);

	// Marking as read and clearing change the counts.
	EXPECT_EQ(204, call("POST", "events/read")["code"]);
	auto m = wsRead(c);
	EXPECT_EQ("event_counts", m["event"]);
	EXPECT_EQ(0, m["data"]["unread"]["warning"]);
	EXPECT_EQ(204, call("DELETE", "events")["code"]);
	m = wsRead(c);
	EXPECT_EQ("event_counts", m["event"]);
	EXPECT_EQ(0, m["data"]["total"]);

	// A user who may only view can't post or clear.
	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(200, http(h, "GET", "/api/v1/events/counts", "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/events", json({ { "text", "x" }, { "severity", "info" } }).dump(), bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "DELETE", "/api/v1/events", "", bearer(viewer)).status);
}

TEST_F(webapi, list_views_send_the_window_and_what_changes) {
	addUser("bob", "bob-password", { "events_view" });
	addUser("eve", "eve-password", { });
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	ASSERT_TRUE(c.upgrade("/api/v1/"));
	wsSend(c, { { "method", "POST" }, { "path", "sessions/authorize" }, { "callback_id", 1 },
		{ "data", { { "username", "admin" }, { "password", "secret-password" } } } });
	ASSERT_EQ(200, wsRead(c)["code"]);

	int id = 100;
	// Requests answer in order, but an update can come in between: skip events when waiting for a reply.
	std::vector<json> events;
	auto call = [&](const string& method, const string& path, const json& data = json()) {
		json m = { { "method", method }, { "path", path }, { "callback_id", ++id } };
		if(!data.is_null()) {
			m["data"] = data;
		}
		wsSend(c, m);
		for(;;) {
			auto reply = wsRead(c);
			if(reply.contains("callback_id") && reply["callback_id"] == id) {
				return reply;
			}
			if(reply.is_null()) {
				return reply;
			}
			events.push_back(reply);
		}
	};
	auto nextUpdate = [&]() {
		if(!events.empty()) {
			auto e = events.front();
			events.erase(events.begin());
			return e;
		}
		return wsRead(c);
	};

	auto sleepMs = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
	// Logging in changes the user (last login): do it before the view starts, so it doesn't show up as a change below.
	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto admin = token();
	WebClient h2;
	ASSERT_TRUE(h2.open(port, false));
	const auto other = token("bob", "bob-password");
	sleepMs(300);
	events.clear();

	// Nothing is sent until the view is started.
	EXPECT_EQ(204, call("POST", "web_users/web_user_view/settings", { { "range_start", 0 }, { "max_count", 2 },
		{ "sort_property", "username" }, { "sort_ascending", true } })["code"]);
	auto m = nextUpdate();
	ASSERT_EQ("web_user_view_updated", m["event"]) << m.dump();
	auto d = m["data"];
	EXPECT_EQ(3, d["matching_items"]);
	EXPECT_EQ(3, d["total_items"]);
	EXPECT_EQ(0, d["range_start"]);
	ASSERT_EQ(2u, d["items"].size());
	EXPECT_EQ("admin", d["items"][0]["id"]);
	EXPECT_EQ("admin", d["items"][0]["properties"]["username"]);
	EXPECT_TRUE(d["items"][0]["properties"]["permissions"].is_array());
	EXPECT_EQ("bob", d["items"][1]["id"]);
	EXPECT_EQ("events_view", d["items"][1]["properties"]["permissions"][0]);

	// A new user sorts to the top: it is sent in full, admin is already in the window (id only), bob falls out.
	ASSERT_EQ(200, http(h, "POST", "/api/v1/web_users", json({ { "username", "aaa" }, { "password", "aaa-password" } }).dump(), bearer(admin)).status);
	m = nextUpdate();
	ASSERT_EQ("web_user_view_updated", m["event"]) << m.dump();
	d = m["data"];
	EXPECT_EQ(4, d["matching_items"]);
	EXPECT_EQ(4, d["total_items"]);
	ASSERT_EQ(2u, d["items"].size());
	EXPECT_EQ("aaa", d["items"][0]["id"]);
	EXPECT_TRUE(d["items"][0].contains("properties"));
	EXPECT_EQ("admin", d["items"][1]["id"]);
	EXPECT_FALSE(d["items"][1].contains("properties")) << "an item that was in the window already is sent without properties";

	// Reading items directly.
	auto items = call("GET", "web_users/web_user_view/items/0/10");
	ASSERT_EQ(200, items["code"]);
	ASSERT_EQ(4u, items["data"].size());
	EXPECT_EQ("aaa", items["data"][0]["id"]);
	EXPECT_EQ("eve", items["data"][3]["username"]);
	EXPECT_EQ(400, call("GET", "web_users/web_user_view/items/9/10")["code"]);
	EXPECT_EQ(400, call("GET", "web_users/web_user_view/items/2/2")["code"]);

	// A filter narrows the list, and the window goes back to the start.
	auto f = call("POST", "web_users/web_user_view/filter", { { "property", "username" }, { "pattern", "b" }, { "method", 0 } });
	ASSERT_EQ(200, f["code"]);
	const int filterId = f["data"]["id"];
	m = nextUpdate();
	ASSERT_EQ("web_user_view_updated", m["event"]) << m.dump();
	d = m["data"];
	EXPECT_EQ(1, d["matching_items"]);
	EXPECT_FALSE(d.contains("total_items")) << "the total didn't change, so it isn't sent again";
	ASSERT_EQ(1u, d["items"].size());
	EXPECT_EQ("bob", d["items"][0]["id"]);

	// A change to an item changes whether it matches.
	ASSERT_EQ(200, http(h2, "POST", "/api/v1/web_users", json({ { "username", "bobby" }, { "password", "bobby-password" } }).dump(), bearer(admin)).status);
	m = nextUpdate();
	ASSERT_EQ("web_user_view_updated", m["event"]) << m.dump();
	EXPECT_EQ(2, m["data"]["matching_items"]);

	// Bad requests.
	auto bad = call("POST", "web_users/web_user_view/filter", { { "property", "username" }, { "pattern", "([" }, { "method", 1 } });
	EXPECT_EQ(422, bad["code"]);
	EXPECT_EQ("pattern", bad["error"]["field"]);
	EXPECT_EQ(422, call("POST", "web_users/web_user_view/settings", { { "sort_property", "no_such_property" } })["code"]);
	EXPECT_EQ(422, call("POST", "web_users/web_user_view/settings", { { "range_start", -1 } })["code"]);
	EXPECT_EQ(400, call("PUT", "web_users/web_user_view/filter/99999", { { "property", "username" }, { "pattern", "x" } })["code"]);

	EXPECT_EQ(204, call("DELETE", "web_users/web_user_view/filter/" + std::to_string(filterId))["code"]);
	m = nextUpdate();
	ASSERT_EQ("web_user_view_updated", m["event"]) << m.dump();
	EXPECT_EQ(5, m["data"]["matching_items"]);
	EXPECT_EQ(400, call("DELETE", "web_users/web_user_view/filter/" + std::to_string(filterId))["code"]);

	// Stopping the view stops the updates.
	EXPECT_EQ(204, call("DELETE", "web_users/web_user_view")["code"]);
	EXPECT_EQ(400, call("DELETE", "web_users/web_user_view")["code"]);
	events.clear();
	ASSERT_EQ(200, http(h2, "POST", "/api/v1/web_users", json({ { "username", "late" }, { "password", "late-password" } }).dump(), bearer(admin)).status);
	EXPECT_TRUE(wsRead(c, 600).is_null()) << "no update after the view was stopped";

	// Without the permission the view isn't there at all.
	EXPECT_EQ(403, http(h, "POST", "/api/v1/web_users/web_user_view/settings", "{}", bearer(other)).status);
}
