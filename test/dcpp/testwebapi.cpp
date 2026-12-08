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

#include <deque>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

#include <dcpp/core/crypto/CryptoManager.h>
#include <dcpp/core/io/File.h>
#include <dcpp/bbs/BBSManager.h>
#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/connection/http/HttpManager.h>
#include <dcpp/connection/socket/BufferedSocket.h>
#include <dcpp/connectivity/ConnectivityManager.h>
#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/hash/HashManager.h>
#include <dcpp/plugins/PluginManager.h>
#include <dcpp/queue/QueueManager.h>
#include <dcpp/search/SearchManager.h>
#include <dcpp/search/SearchResult.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/transfer/download/DownloadManager.h>
#include <dcpp/transfer/upload/UploadManager.h>
#include <dcpp/user/UserMatchManager.h>
#include <dcpp/web/modules/ChatCache.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/modules/CoreSettings.h>
#include <dcpp/web/modules/SettingApi.h>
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
		ConnectivityManager::newInstance();
		HashManager::newInstance();
		HashManager::getInstance()->startup([](float) { });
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
		HashManager::getInstance()->shutdown();
		HashManager::deleteInstance();
		ConnectivityManager::deleteInstance();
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

TEST_F(webapi, the_clients_own_settings_are_read_checked_and_changed_by_key) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	const auto admin = token();

	// What changing them needs done afterwards is reported to the application.
	std::atomic<unsigned> effects { 0 };
	SettingApi::setCoreSettingsChanged([&](unsigned e) { effects |= e; });

	auto r = http(c, "POST", "/api/v1/settings/definitions", json({ { "keys", { "upload_slots", "connection_mode_v4", "upload_speed", "min_segment_size", "away_message" } } }).dump(), bearer(admin));
	ASSERT_EQ(200, r.status);
	ASSERT_EQ(5u, r.body.size());
	EXPECT_EQ("upload_slots", r.body[0]["key"]);
	EXPECT_EQ("number", r.body[0]["type"]);
	EXPECT_EQ(1, r.body[0]["min"]);
	EXPECT_EQ(250, r.body[0]["max"]);
	EXPECT_FALSE(r.body[0].contains("help"));
	EXPECT_EQ(4u, r.body[1]["options"].size());
	EXPECT_FALSE(r.body[2]["options"].empty());
	// A setting this client doesn't have is there, and says so.
	EXPECT_NE(string::npos, r.body[3]["help"].get<string>().find("no such setting"));
	EXPECT_EQ("text", r.body[4]["type"]);
	EXPECT_TRUE(r.body[4]["optional"].get<bool>());

	r = http(c, "POST", "/api/v1/settings/set", json({ { "nick", "Tester" }, { "upload_slots", 7 }, { "show_joins", true }, { "min_segment_size", 4096 } }).dump(), bearer(admin));
	EXPECT_EQ(204, r.status);
	EXPECT_EQ("Tester", SETTING(NICK));
	EXPECT_EQ(7, SETTING(SLOTS));
	EXPECT_TRUE(SETTING(SHOW_JOINS));
	EXPECT_EQ(0u, effects.load());

	r = http(c, "POST", "/api/v1/settings/get", json({ { "keys", { "nick", "upload_slots", "show_joins", "min_segment_size" } } }).dump(), bearer(admin));
	ASSERT_EQ(200, r.status);
	EXPECT_EQ("Tester", r.body["nick"]);
	EXPECT_EQ(7, r.body["upload_slots"]);
	EXPECT_EQ(true, r.body["show_joins"]);
	EXPECT_EQ(4096, r.body["min_segment_size"]);

	// Limits, options and types are checked, and nothing changes when one value is wrong.
	r = http(c, "POST", "/api/v1/settings/set", json({ { "nick", "Other" }, { "upload_slots", 0 } }).dump(), bearer(admin));
	EXPECT_EQ(422, r.status);
	EXPECT_EQ("upload_slots", r.body["field"]);
	EXPECT_EQ("Tester", SETTING(NICK));
	EXPECT_EQ(422, http(c, "POST", "/api/v1/settings/set", json({ { "connection_mode_v4", 99 } }).dump(), bearer(admin)).status);
	EXPECT_EQ(422, http(c, "POST", "/api/v1/settings/set", json({ { "show_joins", "yes" } }).dump(), bearer(admin)).status);

	// A change of the ports is for the connectivity to take up.
	r = http(c, "POST", "/api/v1/settings/set", json({ { "tcp_port", 4321 } }).dump(), bearer(admin));
	EXPECT_EQ(204, r.status);
	EXPECT_EQ(4321, SETTING(TCP_PORT));
	EXPECT_EQ(static_cast<unsigned>(CoreSettings::EFFECT_CONNECTIVITY), effects.load());

	// Sizes the client keeps in bytes are given in MiB; changing what is shared asks for a refresh.
	effects = 0;
	r = http(c, "POST", "/api/v1/settings/set", json({ { "share_max_size", 4096 }, { "share_follow_symlinks", true } }).dump(), bearer(admin));
	EXPECT_EQ(204, r.status);
	EXPECT_EQ(int64_t(4096) * 1024 * 1024, SETTING(SHARING_SKIPLIST_MAXSIZE));
	EXPECT_TRUE(SETTING(FOLLOW_LINKS));
	EXPECT_EQ(static_cast<unsigned>(CoreSettings::EFFECT_SHARE), effects.load());
	SettingsManager::getInstance()->set(SettingsManager::SHARING_SKIPLIST_MAXSIZE, int64_t(1));
	r = http(c, "POST", "/api/v1/settings/get", json({ { "keys", { "share_max_size" } } }).dump(), bearer(admin));
	EXPECT_EQ(1, r.body["share_max_size"]);

	// What automatic detection chose, which is kept apart from the settings typed in.
	SettingsManager::getInstance()->set(SettingsManager::EXTERNAL_IP, "192.0.2.1");
	SettingsManager::getInstance()->set(SettingsManager::AUTO_DETECT_CONNECTION, true);
	ConnectivityManager::getInstance()->set(SettingsManager::EXTERNAL_IP, "192.0.2.2");
	const auto address = [&](const string& mode) {
		auto got = http(c, "POST", "/api/v1/settings/get", json({ { "keys", { "connection_ip_v4" } }, { "value_mode", mode } }).dump(), bearer(admin));
		return got.body.value("connection_ip_v4", string());
	};
	EXPECT_EQ("192.0.2.2", address("current"));
	EXPECT_EQ("192.0.2.2", address("force_auto"));
	EXPECT_EQ("192.0.2.1", address("force_manual"));
	SettingsManager::getInstance()->set(SettingsManager::AUTO_DETECT_CONNECTION, false);
	EXPECT_EQ("192.0.2.1", address("current"));

	// Back to the defaults.
	r = http(c, "POST", "/api/v1/settings/reset", json({ { "keys", { "nick", "upload_slots", "tcp_port" } } }).dump(), bearer(admin));
	EXPECT_EQ(204, r.status);
	EXPECT_EQ(SettingsManager::getInstance()->getDefault(SettingsManager::SLOTS), SETTING(SLOTS));
	r = http(c, "POST", "/api/v1/settings/get_defaults", json({ { "keys", { "upload_slots" } } }).dump(), bearer(admin));
	EXPECT_EQ(SettingsManager::getInstance()->getDefault(SettingsManager::SLOTS), r.body["upload_slots"]);

	SettingApi::setCoreSettingsChanged(nullptr);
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

TEST_F(webapi, asking_twice_for_a_restart_does_not_lock_the_server_up) {
	startServer();
	const auto auth = bearer(token());

	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	EXPECT_EQ(204, http(c, "POST", "/api/v1/system/restart_web", string(), auth).status);
	// A double click: the first restart hasn't happened yet.
	EXPECT_EQ(503, http(c, "POST", "/api/v1/system/restart_web", string(), auth).status);

	// The sessions end with the old server; the new one lets people in again.
	std::this_thread::sleep_for(std::chrono::milliseconds(1500));
	ASSERT_TRUE(waitUntil([this] {
		WebClient again;
		return again.open(port, false) && login(again).status == 200;
	}));

	// And can be restarted again.
	WebClient d;
	ASSERT_TRUE(d.open(port, false));
	EXPECT_EQ(204, http(d, "POST", "/api/v1/system/restart_web", string(), bearer(token())).status);
	std::this_thread::sleep_for(std::chrono::milliseconds(1500));
	ASSERT_TRUE(waitUntil([this] {
		WebClient again;
		return again.open(port, false) && login(again).status == 200;
	}));
}

TEST_F(webapi, a_socket_that_never_logs_in_is_closed) {
	startServer();
	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	ASSERT_TRUE(c.upgrade("/api/v1/"));
	ASSERT_TRUE(waitUntil([&] { return manager().getServer().connectionCount() == 1; }));

	// The server may still be registering the socket when the client sees it, so ask again until it is closed.
	WebClient::Frame f;
	bool closed = false;
	for(int i = 0; i < 20 && !closed; ++i) {
		manager().runMaintenance(GET_TICK() + (WebServerManager::socketAuthTimeoutSeconds + 5) * 1000ull, GET_TIME());
		closed = c.readFrame(f, 250);
	}
	ASSERT_TRUE(closed);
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
	// The files keep their names over updates, so they are asked for again each time.
	EXPECT_NE(string::npos, r.head.find("Cache-Control: no-cache"));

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

TEST_F(webapi, deeply_nested_json_is_refused_without_harm) {
	startServer();
	// As much as a stranger may send.
	const string deep = string(30000, '[') + string(30000, ']');

	// Before signing in, which is where a stranger could try it.
	WebClient ws;
	ASSERT_TRUE(ws.open(port, false));
	ASSERT_TRUE(ws.upgrade("/api/v1/"));
	ws.writeFrame(ws::OP_TEXT, "{\"callback_id\":1,\"method\":\"POST\",\"path\":\"sessions/authorize\",\"data\":" + deep + "}");
	auto reply = wsRead(ws);
	EXPECT_EQ(400, reply["code"]) << reply.dump();

	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	EXPECT_EQ(400, http(c, "POST", "/api/v1/sessions/authorize", deep).status);

	// Brackets inside text don't count.
	const auto bracketName = json({ { "username", string(1000, '[') + "\"{" }, { "password", "x" } }).dump();
	EXPECT_EQ(401, http(c, "POST", "/api/v1/sessions/authorize", bracketName).status);

	EXPECT_EQ(200, login(c).status);
}

TEST_F(webapi, only_signed_in_clients_may_send_much) {
	startServer();
	const auto admin = token();
	const string large(WebServerManager::maxAnonymousSize + 1000, 'a');
	const auto largeLogin = json({ { "username", large }, { "password", "x" } }).dump();

	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		EXPECT_EQ(413, http(c, "POST", "/api/v1/sessions/authorize", largeLogin).status);
	}
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		EXPECT_EQ(413, http(c, "POST", "/temp", large, bearer("not-a-token")).status);
	}
	{
		WebClient c;
		ASSERT_TRUE(c.open(port, false));
		EXPECT_EQ(201, http(c, "POST", "/temp", large, bearer(admin) + "X-File-Name: a.bin\r\n").status);
		// A signed in client's large request reaches the API.
		const auto r = http(c, "POST", "/api/v1/sessions/authorize", largeLogin, bearer(admin));
		EXPECT_NE(413, r.status);
	}

	WebClient ws;
	ASSERT_TRUE(ws.open(port, false));
	ASSERT_TRUE(ws.upgrade("/api/v1/"));
	wsSend(ws, { { "callback_id", 1 }, { "method", "POST" }, { "path", "sessions/authorize" },
		{ "data", { { "username", "admin" }, { "password", "secret-password" } } } });
	ASSERT_EQ(200, wsRead(ws)["code"]);
	wsSend(ws, { { "callback_id", 2 }, { "method", "GET" }, { "path", "system/system_info" }, { "data", { { "padding", large } } } });
	EXPECT_EQ(200, wsRead(ws)["code"]);

	// The same message from a stranger ends the connection.
	WebClient stranger;
	ASSERT_TRUE(stranger.open(port, false));
	ASSERT_TRUE(stranger.upgrade("/api/v1/"));
	wsSend(stranger, { { "callback_id", 1 }, { "method", "GET" }, { "path", "system/system_info" }, { "data", { { "padding", large } } } });
	WebClient::Frame f;
	ASSERT_TRUE(stranger.readFrame(f));
	EXPECT_EQ(ws::OP_CLOSE, f.op);
	ASSERT_GE(f.payload.size(), 2u);
	EXPECT_EQ(1009, (static_cast<uint8_t>(f.payload[0]) << 8) | static_cast<uint8_t>(f.payload[1]));
}

TEST_F(webapi, stopping_does_not_wait_for_an_answer_that_never_comes) {
	startServer();
	const auto admin = token();
	// What the program does while it closes: work for its window thread is thrown away.
	std::atomic<bool> discarded { false };
	manager().setCoreExecutor([&discarded](std::function<void ()>) { discarded = true; });

	WebClient c;
	ASSERT_TRUE(c.open(port, false));
	c.write("GET /api/v1/favorite_directories HTTP/1.1\r\nHost: 127.0.0.1\r\n" + bearer(admin) + "\r\n");
	ASSERT_TRUE(waitUntil([&] { return discarded.load(); }));

	const auto start = clock_type::now();
	manager().stop();
	EXPECT_LT(std::chrono::duration_cast<std::chrono::seconds>(clock_type::now() - start).count(), 15);
	manager().setCoreExecutor(nullptr);
}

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

namespace {

// A logged-in WebSocket that sets events aside while it waits for the answer to a call.
struct WsClient {
	WebClient c;
	int nextId = 1000;
	std::deque<json> events;

	bool open(const string& port) {
		return c.open(port, false) && c.upgrade("/api/v1/");
	}

	json read(int ms = 5000) {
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

	json call(const string& method, const string& path, const json& data = json()) {
		return wait(send(method, path, data));
	}

	// Start a call without waiting for the answer (the server may wait for this very client to do something first).
	int send(const string& method, const string& path, const json& data = json()) {
		const int id = ++nextId;
		json m = { { "method", method }, { "path", path }, { "callback_id", id } };
		if(!data.is_null()) {
			m["data"] = data;
		}
		c.writeFrame(ws::OP_TEXT, m.dump());
		return id;
	}

	json wait(int id) {
		for(;;) {
			auto r = read();
			if(r.is_null()) {
				return r;
			}
			if(r.contains("callback_id") && r["callback_id"] == id) {
				return r;
			}
			events.push_back(r);
		}
	}

	// The next event with the name (others are dropped); null when it doesn't come.
	json event(const string& name, int ms = 5000) {
		for(;;) {
			while(!events.empty()) {
				auto e = events.front();
				events.pop_front();
				if(e.value("event", string()) == name) {
					return e;
				}
			}

			auto r = read(ms);
			if(r.is_null()) {
				return r;
			}
			events.push_back(r);
		}
	}
};

}

// Hubs that really connect need the managers a client has.
class webhubs : public webapi {
protected:
	void SetUp() override {
		webapi::SetUp();
		SearchManager::newInstance();
		UploadManager::newInstance();
		QueueManager::newInstance();
		ShareManager::newInstance();
		BBSManager::newInstance();
		HttpManager::newInstance();
		FavoriteManager::newInstance();
		PluginManager::newInstance();
		UserMatchManager::newInstance();
	}

	void TearDown() override {
		WebServerManager::getInstance()->stop();
		BufferedSocket::waitShutdown();
		UserMatchManager::deleteInstance();
		PluginManager::deleteInstance();
		BBSManager::deleteInstance();
		ShareManager::deleteInstance();
		FavoriteManager::getInstance()->shutdown();
		FavoriteManager::deleteInstance();
		HttpManager::getInstance()->shutdown();
		HttpManager::deleteInstance();
		QueueManager::deleteInstance();
		UploadManager::deleteInstance();
		SearchManager::deleteInstance();
		webapi::TearDown();
	}
};

TEST_F(webhubs, hubs_opened_through_the_api_are_listed_and_closed) {
	addUser("viewer", "viewer-password", { "hubs_view" });
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	for(auto name: { "hub_created", "hub_removed", "hub_updated", "hub_status" }) {
		ASSERT_EQ(204, s.call("POST", string("hubs/listeners/") + name)["code"]);
	}

	// Nothing is open yet.
	auto list = s.call("GET", "hubs");
	ASSERT_EQ(200, list["code"]);
	EXPECT_TRUE(list["data"].empty());

	// Bad addresses are refused before anything is made.
	auto bad = s.call("POST", "hubs", { { "hub_url", "http://example.com" } });
	EXPECT_EQ(422, bad["code"]);
	EXPECT_EQ("hub_url", bad["error"]["field"]);
	EXPECT_EQ(422, s.call("POST", "hubs", json::object())["code"]);

	// A hub nobody listens at: the connection is refused at once, which the hub reports.
	auto created = s.call("POST", "hubs", { { "hub_url", "dchub://127.0.0.1:1" } });
	ASSERT_EQ(200, created["code"]) << created.dump();
	const int id = created["data"]["id"];
	EXPECT_EQ("dchub://127.0.0.1:1", created["data"]["hub_url"]);
	EXPECT_EQ("dchub://127.0.0.1:1", created["data"]["identity"]["name"]);

	auto ev = s.event("hub_created");
	ASSERT_FALSE(ev.is_null());
	EXPECT_EQ(id, ev["data"]["id"]);

	// The same address again is a conflict.
	EXPECT_EQ(409, s.call("POST", "hubs", { { "hub_url", "dchub://127.0.0.1:1" } })["code"]);

	EXPECT_EQ(200, s.call("GET", "hubs/" + std::to_string(id))["code"]);
	EXPECT_EQ(404, s.call("GET", "hubs/99999")["code"]);
	auto found = s.call("POST", "hubs/find_by_url", { { "hub_url", "dchub://127.0.0.1:1" } });
	ASSERT_EQ(200, found["code"]);
	EXPECT_EQ(id, found["data"]["id"]);
	EXPECT_EQ(404, s.call("POST", "hubs/find_by_url", { { "hub_url", "dchub://nowhere:1" } })["code"]);

	// The refused connection ends in "disconnected", and the hub says why in its chat.
	const string path = "hubs/" + std::to_string(id);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["connect_state"]["id"].get<string>() == "disconnected"; }));
	json statusEvent = s.event("hub_status");
	ASSERT_FALSE(statusEvent.is_null());
	EXPECT_EQ(id, statusEvent["id"]);
	auto messages = s.call("GET", path + "/messages/50");
	ASSERT_EQ(200, messages["code"]);
	ASSERT_FALSE(messages["data"].empty());
	bool sawError = false;
	for(const auto& m: messages["data"]) {
		ASSERT_TRUE(m.contains("log_message"));
		if(m["log_message"]["severity"] == "error") {
			sawError = true;
		}
	}
	EXPECT_TRUE(sawError);

	// Reconnecting works on the hub, and the viewer can look but not touch.
	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(200, http(h, "GET", "/api/v1/hubs", "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "DELETE", "/api/v1/" + path, "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/hubs", json({ { "hub_url", "dchub://127.0.0.1:2" } }).dump(), bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/" + path + "/chat_message", json({ { "text", "x" } }).dump(), bearer(viewer)).status);

	// Closing removes it everywhere.
	EXPECT_EQ(204, s.call("DELETE", path)["code"]);
	ev = s.event("hub_removed");
	ASSERT_FALSE(ev.is_null());
	EXPECT_EQ(id, ev["data"]["id"]);
	EXPECT_TRUE(s.call("GET", "hubs")["data"].empty());
	EXPECT_EQ(404, s.call("GET", path)["code"]);
}

TEST_F(webhubs, a_hub_a_window_owns_can_be_chatted_in_but_not_closed) {
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	ASSERT_EQ(204, s.call("POST", "hubs/listeners/hub_created")["code"]);
	ASSERT_EQ(204, s.call("POST", "hubs/listeners/hub_message")["code"]);
	ASSERT_EQ(204, s.call("POST", "hubs/listeners/hub_updated")["code"]);

	// What a hub window does: make the hub and listen to it.
	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	auto ev = s.event("hub_created");
	ASSERT_FALSE(ev.is_null());
	const int id = ev["data"]["id"];
	EXPECT_EQ(static_cast<int>(client->getUniqueId()), id);
	const string path = "hubs/" + std::to_string(id);

	// Users and chat that come from the hub.
	client->emulateCommand("$MyINFO $ALL alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$alice@example.com$1234567$");
	// No connection speed: a bot.
	client->emulateCommand("$MyINFO $ALL robot beep<Bot V:1,M:A,H:0/0/0,S:0>$ $" "" "$$0$");
	client->emulateCommand("<alice> hello http://example.com/x. bye");
	client->emulateCommand("<robot> beep boop");

	auto msg = s.event("hub_message");
	ASSERT_FALSE(msg.is_null());
	EXPECT_EQ(id, msg["id"]);
	EXPECT_EQ("alice", msg["data"]["from"]["nick"]);
	EXPECT_EQ(id, msg["data"]["from"]["hub_session_id"]);
	EXPECT_FALSE(msg["data"]["is_read"].get<bool>());
	ASSERT_EQ(1u, msg["data"]["highlights"].size());
	const json link = msg["data"]["highlights"][0];
	EXPECT_EQ("link_url", link["type"]);
	EXPECT_EQ("http://example.com/x", link["text"]);
	EXPECT_EQ(6, link["position"]["start"]);
	EXPECT_EQ(26, link["position"]["end"]);

	// A message of the bot counts as a bot message, not a user one.
	auto got = s.call("GET", path);
	ASSERT_EQ(200, got["code"]);
	EXPECT_TRUE(waitUntil([&] {
		auto c = s.call("GET", path)["data"]["message_counts"]["unread"];
		return c["user"].get<int>() == 1 && c["bot"].get<int>() == 1;
	}));

	auto users = s.call("GET", path + "/users/0/10");
	ASSERT_EQ(200, users["code"]);
	ASSERT_EQ(2u, users["data"].size());
	json alice;
	for(const auto& u: users["data"]) {
		if(u["nick"] == "alice") alice = u;
	}
	ASSERT_FALSE(alice.is_null());
	EXPECT_EQ(1234567, alice["share_size"]);
	EXPECT_EQ("some description", alice["description"]);
	EXPECT_EQ("alice@example.com", alice["email"]);
	EXPECT_EQ("dchub://127.0.0.1:1", alice["hub_url"]);
	EXPECT_EQ(200, s.call("GET", path + "/users/" + std::to_string(alice["id"].get<int>()))["code"]);
	EXPECT_EQ(200, s.call("GET", path + "/users/" + alice["cid"].get<string>())["code"]);
	EXPECT_EQ(404, s.call("GET", path + "/users/987654")["code"]);

	auto counts = s.call("GET", path + "/counts");
	ASSERT_EQ(200, counts["code"]);
	EXPECT_EQ(2, counts["data"]["user_count"]);
	EXPECT_EQ(1234567, counts["data"]["share_size"]);

	// The list view of the users: window, properties and an update when somebody changes.
	ASSERT_EQ(204, s.call("POST", path + "/hub_user_view/settings", { { "range_start", 0 }, { "max_count", 10 }, { "sort_property", "nick" }, { "sort_ascending", true } })["code"]);
	auto view = s.event("hub_user_view_updated");
	ASSERT_FALSE(view.is_null());
	EXPECT_EQ(id, view["id"]);
	ASSERT_TRUE(view["data"].contains("items"));
	ASSERT_EQ(2u, view["data"]["items"].size());
	EXPECT_EQ("alice", view["data"]["items"][0]["properties"]["nick"]);
	EXPECT_EQ("robot", view["data"]["items"][1]["properties"]["nick"]);

	// Marking as read and clearing change the counts; messages come back oldest first as chat messages.
	auto listed = s.call("GET", path + "/messages/50");
	ASSERT_EQ(200, listed["code"]);
	ASSERT_EQ(2u, listed["data"].size());
	EXPECT_TRUE(listed["data"][0].contains("chat_message"));
	EXPECT_EQ("hello http://example.com/x. bye", listed["data"][0]["chat_message"]["text"]);
	EXPECT_EQ(204, s.call("POST", path + "/messages/read")["code"]);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["message_counts"]["unread"]["user"].get<int>() == 0; }));
	auto hl = s.call("GET", path + "/messages/highlights/" + std::to_string(link["id"].get<int>()));
	ASSERT_EQ(200, hl["code"]);
	EXPECT_EQ("http://example.com/x", hl["data"]["text"]);
	EXPECT_EQ(404, s.call("GET", path + "/messages/highlights/99999999")["code"]);

	// Sending needs a connected hub; the error says so, and sending to all hubs counts the ones that took it.
	auto sent = s.call("POST", path + "/chat_message", { { "text", "hi" } });
	EXPECT_EQ(500, sent["code"]);
	EXPECT_NE(string::npos, sent["error"]["message"].get<string>().find("not connected"));
	EXPECT_EQ(422, s.call("POST", path + "/chat_message", json::object())["code"]);
	auto all = s.call("POST", "hubs/chat_message", { { "text", "hi" } });
	ASSERT_EQ(200, all["code"]);
	EXPECT_EQ(0, all["data"]["sent"]);

	// A status line written through the API is in the chat and counted.
	ASSERT_EQ(204, s.call("POST", "hubs/listeners/hub_status")["code"]);
	EXPECT_EQ(204, s.call("POST", path + "/status_message", { { "text", "note" }, { "severity", "warning" } })["code"]);
	auto status = s.event("hub_status");
	ASSERT_FALSE(status.is_null());
	EXPECT_EQ("note", status["data"]["text"]);
	EXPECT_EQ("warning", status["data"]["severity"]);
	EXPECT_EQ("system", status["data"]["type"]);
	EXPECT_EQ(422, s.call("POST", path + "/status_message", { { "text", "x" }, { "severity", "loud" } })["code"]);
	auto sentStatus = s.call("POST", "hubs/status_message", { { "text", "to all" }, { "severity", "info" }, { "hub_urls", { "dchub://127.0.0.1:1", "dchub://nowhere:1" } } });
	ASSERT_EQ(200, sentStatus["code"]);
	EXPECT_EQ(1, sentStatus["data"]["sent"]);

	// Settings that the API may change.
	EXPECT_EQ(204, s.call("PATCH", path, { { "show_joins", true } })["code"]);
	auto updated = s.event("hub_updated");
	while(!updated.is_null() && !updated["data"].contains("settings")) {
		updated = s.event("hub_updated");
	}
	ASSERT_FALSE(updated.is_null());
	EXPECT_TRUE(updated["data"]["settings"]["show_joins"].get<bool>());
	EXPECT_TRUE(s.call("GET", path)["data"]["settings"]["show_joins"].get<bool>());

	// Clearing the chat empties it.
	EXPECT_EQ(204, s.call("DELETE", path + "/messages")["code"]);
	EXPECT_TRUE(s.call("GET", path + "/messages/50")["data"].empty());
	EXPECT_EQ(0, s.call("GET", path)["data"]["message_counts"]["total"]);

	// Statistics over the users of all hubs.
	auto stats = s.call("GET", "hubs/stats");
	ASSERT_EQ(200, stats["code"]);
	EXPECT_EQ(2, stats["data"]["total_users"]);
	EXPECT_EQ(2, stats["data"]["unique_users"]);

	// A window's hub can't be closed through the API.
	EXPECT_EQ(403, s.call("DELETE", path)["code"]);

	// A user who leaves is gone from the list.
	client->emulateCommand("$Quit alice");
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path + "/counts")["data"]["user_count"].get<int>() == 1; }));

	// The window closing the hub removes it from the API.
	ASSERT_EQ(204, s.call("POST", "hubs/listeners/hub_removed")["code"]);
	ClientManager::getInstance()->putClient(client);
	ev = s.event("hub_removed");
	ASSERT_FALSE(ev.is_null());
	EXPECT_EQ(404, s.call("GET", path)["code"]);
}

TEST_F(webhubs, commands_are_events_replies_can_target_a_session_and_users_have_events) {
	startServer();
	WsClient s, t;
	ASSERT_TRUE(s.open(port));
	ASSERT_TRUE(t.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	ASSERT_EQ(200, t.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	ASSERT_EQ(204, s.call("POST", "hubs/listeners/hub_created")["code"]);

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	auto ev = s.event("hub_created");
	ASSERT_FALSE(ev.is_null());
	const int id = ev["data"]["id"];
	const string path = "hubs/" + std::to_string(id);
	EXPECT_EQ(0, ev["data"]["share_profile"]["id"]);

	for(auto name: { "hub_text_command", "hub_status", "hub_user_connected", "hub_user_updated", "hub_user_disconnected", "hub_updated" }) {
		ASSERT_EQ(204, s.call("POST", path + "/listeners/" + name)["code"]);
	}
	ASSERT_EQ(204, t.call("POST", path + "/listeners/hub_status")["code"]);

	// The user events carry the user, like the user list does.
	client->emulateCommand("$MyINFO $ALL alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)$$1234567$");
	auto connected = s.event("hub_user_connected");
	ASSERT_FALSE(connected.is_null());
	EXPECT_EQ(id, connected["id"]);
	EXPECT_EQ("alice", connected["data"]["nick"]);
	client->emulateCommand("$MyINFO $ALL alice other description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)$$1234567$");
	auto changed = s.event("hub_user_updated");
	ASSERT_FALSE(changed.is_null());
	EXPECT_EQ("other description", changed["data"]["description"]);
	client->emulateCommand("$Quit alice");
	auto gone = s.event("hub_user_disconnected");
	ASSERT_FALSE(gone.is_null());
	EXPECT_EQ("alice", gone["data"]["nick"]);

	// Text that starts with a slash is a command: the listeners get it, the hub doesn't (so a hub that
	// isn't connected is no problem either).
	auto sent = s.call("POST", path + "/chat_message", { { "text", "/greet \"big world\" x" } });
	EXPECT_EQ(204, sent["code"]);
	auto command = s.event("hub_text_command");
	ASSERT_FALSE(command.is_null());
	EXPECT_EQ(id, command["id"]);
	EXPECT_EQ("greet", command["data"]["command"]);
	ASSERT_EQ(2u, command["data"]["args"].size());
	EXPECT_EQ("big world", command["data"]["args"][0]);
	EXPECT_EQ("x", command["data"]["args"][1]);
	EXPECT_NE(std::find(command["data"]["permissions"].begin(), command["data"]["permissions"].end(), "admin"), command["data"]["permissions"].end());
	const string owner = command["data"]["owner"];
	EXPECT_EQ(0u, owner.find("session:"));
	// A lone slash says nothing; ordinary text still needs a connected hub.
	EXPECT_EQ(204, s.call("POST", path + "/chat_message", { { "text", "/" } })["code"]);
	EXPECT_EQ(500, s.call("POST", path + "/chat_message", { { "text", "hi" } })["code"]);
	auto all = s.call("POST", "hubs/chat_message", { { "text", "/greet" }, { "hub_urls", { "dchub://127.0.0.1:1" } } });
	ASSERT_EQ(200, all["code"]);
	EXPECT_EQ(0, all["data"]["sent"]);

	// An answer to a command goes to the session that asked, is labeled with the user that posted it, and isn't kept in the chat.
	EXPECT_EQ(204, t.call("POST", path + "/status_message", { { "text", "for you" }, { "severity", "notify" }, { "owner", owner } })["code"]);
	auto reply = s.event("hub_status");
	ASSERT_FALSE(reply.is_null());
	EXPECT_EQ("for you", reply["data"]["text"]);
	EXPECT_EQ("admin", reply["data"]["label"]);
	EXPECT_TRUE(t.event("hub_status", 300).is_null());
	EXPECT_TRUE(s.call("GET", path + "/messages/50")["data"].empty());
	// Without an owner everybody gets it, and it stays.
	EXPECT_EQ(204, s.call("POST", path + "/status_message", { { "text", "to all" }, { "severity", "info" } })["code"]);
	EXPECT_EQ("to all", t.event("hub_status")["data"]["text"]);
	EXPECT_EQ(1u, s.call("GET", path + "/messages/50")["data"].size());

	// A hub can be saved as a favorite once.
	auto fav = s.call("POST", path + "/favorite");
	ASSERT_EQ(200, fav["code"]);
	EXPECT_EQ("dchub://127.0.0.1:1", fav["data"]["hub_url"]);
	EXPECT_EQ(fav["data"]["id"], s.call("GET", path)["data"]["favorite_hub"]);
	json favUpdate;
	do {
		favUpdate = s.event("hub_updated");
	} while(!favUpdate.is_null() && !favUpdate["data"].contains("favorite_hub"));
	ASSERT_FALSE(favUpdate.is_null());
	EXPECT_EQ(fav["data"]["id"], favUpdate["data"]["favorite_hub"]);
	EXPECT_EQ(400, s.call("POST", path + "/favorite")["code"]);
	EXPECT_EQ(204, s.call("DELETE", "favorite_hubs/" + std::to_string(fav["data"]["id"].get<int>()))["code"]);
	do {
		favUpdate = s.event("hub_updated");
	} while(!favUpdate.is_null() && !favUpdate["data"].contains("favorite_hub"));
	ASSERT_FALSE(favUpdate.is_null());
	EXPECT_TRUE(favUpdate["data"]["favorite_hub"].is_null());

	// A client that says its user is active counts against the automatic away of an idle computer.
	EXPECT_GT(manager().getUserIdleMillis(), 60ull * 60 * 1000);
	EXPECT_EQ(204, s.call("POST", "sessions/activity", { { "user_active", false } })["code"]);
	EXPECT_GT(manager().getUserIdleMillis(), 60ull * 60 * 1000);
	EXPECT_EQ(204, s.call("POST", "sessions/activity", { { "user_active", true } })["code"]);
	EXPECT_LT(manager().getUserIdleMillis(), 60ull * 1000);

	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, private_chats_start_with_a_message_and_can_be_opened_and_closed) {
	addUser("viewer", "viewer-password", { "private_chat_view" });
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	for(auto name: { "private_chat_created", "private_chat_removed", "private_chat_message", "private_chat_updated" }) {
		ASSERT_EQ(204, s.call("POST", string("private_chat/listeners/") + name)["code"]);
	}

	EXPECT_TRUE(s.call("GET", "private_chat")["data"].empty());

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	client->emulateCommand("$MyINFO $ALL alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$1234567$");
	client->emulateCommand("$To: me From: alice $<alice> psst http://example.com/");

	auto created = s.event("private_chat_created");
	ASSERT_FALSE(created.is_null());
	const string cid = created["data"]["id"];
	EXPECT_EQ(cid, created["data"]["user"]["cid"]);
	EXPECT_EQ("alice", created["data"]["user"]["nicks"]);
	EXPECT_EQ("dchub://127.0.0.1:1", created["data"]["user"]["hub_url"]);
	EXPECT_EQ("disconnected", created["data"]["ccpm_state"]["id"]);

	auto msg = s.event("private_chat_message");
	ASSERT_FALSE(msg.is_null());
	EXPECT_EQ(cid, msg["id"]);
	EXPECT_EQ("psst http://example.com/", msg["data"]["text"]);
	EXPECT_EQ("alice", msg["data"]["from"]["nick"]);
	EXPECT_EQ("alice", msg["data"]["reply_to"]["nick"]);
	EXPECT_TRUE(msg["data"].contains("to"));
	ASSERT_EQ(1u, msg["data"]["highlights"].size());
	EXPECT_EQ("http://example.com/", msg["data"]["highlights"][0]["text"]);

	const string path = "private_chat/" + cid;
	auto list = s.call("GET", "private_chat");
	ASSERT_EQ(1u, list["data"].size());
	EXPECT_EQ(cid, list["data"][0]["id"]);
	EXPECT_EQ(200, s.call("GET", path)["code"]);
	EXPECT_EQ(404, s.call("GET", "private_chat/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA")["code"]);

	// Unread until marked read.
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["message_counts"]["unread"]["user"].get<int>() == 1; }));
	auto messages = s.call("GET", path + "/messages/20");
	ASSERT_EQ(200, messages["code"]);
	ASSERT_EQ(1u, messages["data"].size());
	EXPECT_TRUE(messages["data"][0].contains("chat_message"));
	EXPECT_EQ(204, s.call("POST", path + "/messages/read")["code"]);
	EXPECT_EQ(0, s.call("GET", path)["data"]["message_counts"]["unread"]["user"]);

	// Opening a chat that exists is a conflict; one that doesn't is made.
	EXPECT_EQ(409, s.call("POST", "private_chat", { { "user", { { "cid", cid }, { "hub_url", "dchub://127.0.0.1:1" } } } })["code"]);
	EXPECT_EQ(422, s.call("POST", "private_chat", { { "user", { { "cid", "nonsense" } } } })["code"]);
	EXPECT_EQ(404, s.call("POST", "private_chat", { { "user", { { "cid", "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB" } } } })["code"]);

	// Sending needs a connected hub.
	auto sent = s.call("POST", path + "/chat_message", { { "text", "hello" } });
	EXPECT_EQ(500, sent["code"]);
	auto sentTop = s.call("POST", "private_chat/chat_message", { { "user", { { "cid", cid }, { "hub_url", "dchub://127.0.0.1:1" } } }, { "text", "hello" } });
	EXPECT_EQ(500, sentTop["code"]);
	EXPECT_EQ(501, s.call("POST", path + "/ccpm")["code"]);
	EXPECT_EQ(204, s.call("POST", path + "/typing")["code"]);

	// The chat follows its user going away and coming back.
	client->emulateCommand("$Quit alice");
	auto updated = s.event("private_chat_updated");
	ASSERT_FALSE(updated.is_null());
	EXPECT_EQ(cid, updated["id"]);
	EXPECT_TRUE(updated["data"].contains("user") || updated["data"].contains("message_counts"));

	// A viewer can read the chat but not close it.
	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(200, http(h, "GET", "/api/v1/" + path, "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "DELETE", "/api/v1/" + path, "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/" + path + "/chat_message", json({ { "text", "x" } }).dump(), bearer(viewer)).status);

	EXPECT_EQ(204, s.call("DELETE", path)["code"]);
	auto removed = s.event("private_chat_removed");
	ASSERT_FALSE(removed.is_null());
	EXPECT_EQ(cid, removed["data"]["id"]);
	EXPECT_EQ(404, s.call("GET", path)["code"]);
	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, connectivity_status_and_the_users_module) {
	addUser("viewer", "viewer-password", { "hubs_view" });
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);

	// connectivity
	for(auto name: { "connectivity_detection_message", "connectivity_detection_started", "connectivity_detection_finished" }) {
		ASSERT_EQ(204, s.call("POST", string("connectivity/listeners/") + name)["code"]);
	}
	auto status = s.call("GET", "connectivity/status");
	ASSERT_EQ(200, status["code"]);
	EXPECT_TRUE(status["data"]["status_v4"].contains("auto_detect"));
	EXPECT_TRUE(status["data"]["status_v4"].contains("text"));
	EXPECT_TRUE(status["data"]["status_v6"].contains("bind_address"));
	EXPECT_TRUE(status["data"].contains("tcp_port"));
	EXPECT_TRUE(status["data"].contains("udp_port"));

	// users
	for(auto name: { "user_connected", "user_updated", "user_disconnected" }) {
		ASSERT_EQ(204, s.call("POST", string("users/listeners/") + name)["code"]);
	}

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	client->emulateCommand("$MyINFO $ALL [DE]alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$1234567$");
	client->emulateCommand("$MyINFO $ALL bob some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$7654321$");

	auto connected = s.event("user_connected");
	ASSERT_FALSE(connected.is_null());
	const string cid = connected["data"]["user"]["cid"];
	EXPECT_EQ(cid, connected["data"]["user"]["id"]);

	auto user = s.call("GET", "users/" + cid);
	ASSERT_EQ(200, user["code"]);
	EXPECT_EQ(cid, user["data"]["cid"]);
	EXPECT_EQ(404, s.call("GET", "users/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA")["code"]);

	// Nicks match from the start first; a leading tag can be skipped.
	auto found = s.call("POST", "users/search_nicks", { { "pattern", "ali" }, { "max_results", 10 } });
	ASSERT_EQ(200, found["code"]);
	ASSERT_EQ(1u, found["data"].size());
	EXPECT_EQ("[DE]alice", found["data"][0]["nick"]);
	found = s.call("POST", "users/search_nicks", { { "pattern", "ali" }, { "max_results", 10 }, { "ignore_prefixes", false } });
	EXPECT_EQ(1u, found["data"].size());
	found = s.call("POST", "users/search_nicks", { { "pattern", "b" }, { "max_results", 1 } });
	ASSERT_EQ(1u, found["data"].size());
	EXPECT_EQ("bob", found["data"][0]["nick"]);
	found = s.call("POST", "users/search_nicks", { { "pattern", "zzz" }, { "max_results", 10 } });
	EXPECT_TRUE(found["data"].empty());
	found = s.call("POST", "users/search_nicks", { { "pattern", "ali" }, { "max_results", 10 }, { "hub_urls", json::array({ "dchub://nowhere:1" }) } });
	EXPECT_TRUE(found["data"].empty());

	auto hinted = s.call("POST", "users/search_hinted_user", { { "user", { { "cid", cid }, { "hub_url", "dchub://127.0.0.1:1" } } } });
	ASSERT_EQ(200, hinted["code"]);
	EXPECT_EQ(cid, hinted["data"]["cid"]);
	EXPECT_EQ("dchub://127.0.0.1:1", hinted["data"]["hub_url"]);
	EXPECT_EQ(404, s.call("POST", "users/search_hinted_user", { { "user", { { "cid", "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB" } } } })["code"]);

	// The ignore list is the user match definitions made to ignore one user.
	ASSERT_EQ(204, s.call("POST", "users/listeners/ignored_user_added")["code"]);
	ASSERT_EQ(204, s.call("POST", "users/listeners/ignored_user_removed")["code"]);
	auto ignores = s.call("GET", "users/ignores");
	ASSERT_EQ(200, ignores["code"]);
	EXPECT_TRUE(ignores["data"].empty());
	EXPECT_EQ(404, s.call("DELETE", "users/ignores/" + cid)["code"]);
	EXPECT_EQ(404, s.call("POST", "users/ignores/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA")["code"]);

	ASSERT_EQ(204, s.call("POST", "users/ignores/" + cid)["code"]);
	auto ignoredEvent = s.event("ignored_user_added");
	ASSERT_FALSE(ignoredEvent.is_null());
	EXPECT_EQ(cid, ignoredEvent["data"]["cid"]);
	ignores = s.call("GET", "users/ignores");
	ASSERT_EQ(1u, ignores["data"].size());
	EXPECT_EQ(cid, ignores["data"][0]["user"]["cid"]);
	EXPECT_EQ(0, ignores["data"][0]["ignored_messages"]);
	const auto flagged = [&] {
		const auto flags = s.call("GET", "users/" + cid)["data"]["flags"];
		return std::find(flags.begin(), flags.end(), "ignored") != flags.end();
	};
	EXPECT_TRUE(flagged());
	// Ignoring again doesn't add a second entry.
	ASSERT_EQ(204, s.call("POST", "users/ignores/" + cid)["code"]);
	EXPECT_EQ(1u, s.call("GET", "users/ignores")["data"].size());

	ASSERT_EQ(204, s.call("DELETE", "users/ignores/" + cid)["code"]);
	// A connected hub matches its users again; this one isn't, so the user is told about once more.
	client->emulateCommand("$MyINFO $ALL [DE]alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$1234567$");
	auto unignoredEvent = s.event("ignored_user_removed");
	ASSERT_FALSE(unignoredEvent.is_null());
	EXPECT_EQ(cid, unignoredEvent["data"]["cid"]);
	EXPECT_TRUE(s.call("GET", "users/ignores")["data"].empty());
	EXPECT_FALSE(flagged());

	// A definition made at the computer shows up too, and one the person wrote is left alone.
	{
		UserMatch own;
		own.name = "own rule";
		own.setFlag(UserMatch::IGNORE_CHAT);
		UserMatch::Rule rule;
		rule.field = UserMatch::Rule::CID;
		rule.pattern = cid;
		rule.setMethod(UserMatch::Rule::EXACT);
		own.addRule(std::move(rule));
		auto list = UserMatchManager::getInstance()->getList();
		list.push_back(std::move(own));
		UserMatchManager::getInstance()->setList(std::move(list));
	}
	EXPECT_TRUE(s.call("GET", "users/ignores")["data"].empty());
	EXPECT_EQ(404, s.call("DELETE", "users/ignores/" + cid)["code"]);
	EXPECT_EQ(1u, UserMatchManager::getInstance()->getList().size());
	UserMatchManager::getInstance()->setList({ });

	EXPECT_EQ(200, s.call("POST", "users/slots/" + cid, { { "hub_url", "dchub://127.0.0.1:1" } })["code"]);

	client->emulateCommand("$Quit bob");
	auto updatedOrGone = s.event("user_disconnected");
	ASSERT_FALSE(updatedOrGone.is_null());
	EXPECT_TRUE(updatedOrGone["data"]["went_offline"].get<bool>());

	// Reading users is open to every account, settings are not.
	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(200, http(h, "GET", "/api/v1/users/" + cid, "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "GET", "/api/v1/users/ignores", "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/users/slots/" + cid, "{}", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "GET", "/api/v1/connectivity/status", "", bearer(viewer)).status);

	ClientManager::getInstance()->putClient(client);
}

TEST(webchat, text_from_a_hub_is_kept_within_bounds) {
	// A message built to be slow or large: thousands of links and mentions.
	string text;
	while(text.size() < 300 * 1024) {
		text += "http://example.com/\xc3\xa9 me ";
	}

	ChatCache cache;
	const auto message = cache.addChat(text, json(), json(), json(), false, true, 0, "me", false);
	EXPECT_LE(message->text.size(), 64u * 1024 + 3);
	EXPECT_EQ("...", message->text.substr(message->text.size() - 3));
	EXPECT_LE(message->highlights.size(), 120u);
	EXPECT_TRUE(message->hasMention);
	// The cut doesn't split a character, so the text is still valid UTF-8.
	EXPECT_NO_THROW(json(message->text).dump());
}

TEST(webchat, release_names_and_magnet_links_are_highlighted) {
	const auto releases = [](const string& text) {
		std::vector<string> found;
		for(const auto& h: ChatCache::parseHighlights(text, string())) {
			if(h.tag == "release") {
				EXPECT_EQ(ChatHighlight::LINK_TEXT, h.type);
				EXPECT_EQ(h.text, text.substr(h.start, h.end - h.start));
				found.push_back(h.text);
			}
		}
		return found;
	};

	using List = std::vector<string>;
	EXPECT_EQ(List({ "Some.Title.2024.720p-GROUP" }), releases("Some.Title.2024.720p-GROUP"));
	EXPECT_EQ(List({ "Some.Title.2024.720p-GROUP" }), releases("get Some.Title.2024.720p-GROUP, now"));
	EXPECT_EQ(List({ "Some_Title-GRP" }), releases("Some_Title-GRP"));
	EXPECT_EQ(List({ "Artist-Album-2024-GRP" }), releases("new: Artist-Album-2024-GRP! ok"));
	EXPECT_EQ(List({ "A.B-cd", "C.D-ef" }), releases("A.B-cd and C.D-ef"));
	// Not releases: ordinary words, no capital, no group, a dash without a year, too long.
	EXPECT_EQ(List(), releases("a well-known e-mail address, e.g. this-one"));
	EXPECT_EQ(List(), releases("some.title.2024-group"));
	EXPECT_EQ(List(), releases("Some.Title.2024"));
	EXPECT_EQ(List(), releases("Some.Title-G"));
	EXPECT_EQ(List(), releases("Wi-Fi-AB"));
	EXPECT_EQ(List(), releases("Title.-GRP"));
	EXPECT_EQ(List(), releases("A." + string(300, 'b') + "-GRP"));
	// At the end of the text nothing may follow the name.
	EXPECT_EQ(List(), releases("Some.Title.2024-GRP!"));
	// Text from anyone: long runs of the characters the rule is made of are handled at once.
	string hostile;
	for(int i = 0; i < 20000; ++i) {
		hostile += "A-1111.";
	}
	EXPECT_EQ(List(), releases(hostile));
	// A name inside a link belongs to the link.
	EXPECT_EQ(List(), releases("http://example.com/Some.Title.2024-GRP"));

	const auto tth = string("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
	const auto highlights = ChatCache::parseHighlights("magnet:?xt=urn:tree:tiger:" + tth + "&xl=5&dn=song.mp3 yes", string());
	ASSERT_EQ(1u, highlights.size());
	EXPECT_EQ("magnet", highlights[0].tag);
	EXPECT_EQ(tth, highlights[0].tth);
	EXPECT_EQ("song.mp3", highlights[0].fileName);
	const auto serialized = ChatCache::serializeHighlight(highlights[0]);
	EXPECT_EQ("audio", serialized["content_type"]);
	EXPECT_TRUE(serialized["dupe"].is_null());
}

TEST_F(webhubs, the_away_state_tells_idling_from_a_choice) {
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	ASSERT_EQ(204, s.call("POST", "system/listeners/away_state")["code"]);
	EXPECT_EQ("off", s.call("GET", "system/away")["data"]["id"]);

	// What the main window does when the computer is left alone, and when somebody comes back.
	Util::setIdleAway(true);
	TimerManager::getInstance()->fire(TimerManagerListener::Second(), 1000);
	auto changed = s.event("away_state");
	ASSERT_FALSE(changed.is_null());
	EXPECT_EQ("idle", changed["data"]["id"]);
	Util::setIdleAway(false);
	TimerManager::getInstance()->fire(TimerManagerListener::Second(), 2000);
	changed = s.event("away_state");
	ASSERT_FALSE(changed.is_null());
	EXPECT_EQ("off", changed["data"]["id"]);

	// A choice made while idle stays when somebody comes back.
	Util::setIdleAway(true);
	EXPECT_EQ("manual", s.call("POST", "system/away", { { "away", true } })["data"]["id"]);
	Util::setIdleAway(false);
	EXPECT_EQ("manual", s.call("GET", "system/away")["data"]["id"]);
	EXPECT_EQ("off", s.call("POST", "system/away", { { "away", false } })["data"]["id"]);
	EXPECT_FALSE(Util::getAway());
}

TEST_F(webhubs, the_features_an_adc_hub_announces_are_listed) {
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);

	// A hub that gets as far as telling its name.
	Socket listener(Socket::TYPE_TCP);
	listener.setV4only(true);
	listener.setLocalIp4("127.0.0.1");
	const auto hubPort = listener.listen("0");
	auto* client = ClientManager::getInstance()->getClient("adc://127.0.0.1:" + hubPort);
	// The hub has to go before the managers do, whatever way the test ends.
	std::shared_ptr<void> opened(nullptr, [client](void*) { ClientManager::getInstance()->putClient(client); });
	client->connect();
	ASSERT_TRUE(listener.wait(5000, true, false).first);
	Socket hub(Socket::TYPE_TCP);
	hub.accept(listener);
	char buffer[1024];
	ASSERT_TRUE(hub.wait(5000, true, false).first);
	ASSERT_GT(hub.read(buffer, sizeof(buffer)), 0);

	// A later command can take a feature back.
	const string lines = "ISUP ADBASE ADTIGR ADPING\n" "ISID AAAB\n" "ISUP RMPING ADUCMD\n" "IINF CT32 NITest\\sHub\n";
	hub.writeAll(lines.data(), static_cast<int>(lines.size()), 5000);

	const string path = "hubs/" + std::to_string(client->getUniqueId());
	EXPECT_TRUE(waitUntil([&] {
		auto got = s.call("GET", path);
		return got["code"] == 200 && got["data"]["identity"]["name"] == "Test Hub";
	}));
	EXPECT_EQ(json({ "BASE", "TIGR", "UCMD" }), s.call("GET", path)["data"]["identity"]["supports"]);
}

TEST_F(webhubs, histories_remember_strings_and_recent_sessions) {
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);

	EXPECT_TRUE(s.call("GET", "histories/strings/search_pattern")["data"].empty());
	EXPECT_EQ(204, s.call("POST", "histories/strings/search_pattern", { { "string", "one" } })["code"]);
	EXPECT_EQ(204, s.call("POST", "histories/strings/search_pattern", { { "string", "two" } })["code"]);
	EXPECT_EQ(204, s.call("POST", "histories/strings/search_pattern", { { "string", "one" } })["code"]);
	auto strings = s.call("GET", "histories/strings/search_pattern");
	ASSERT_EQ(2u, strings["data"].size());
	EXPECT_EQ("one", strings["data"][0]);
	EXPECT_EQ("two", strings["data"][1]);
	EXPECT_EQ(400, s.call("GET", "histories/strings/nonsense")["code"]);

	// They are kept in a file and come back after a restart.
	manager().stop();
	manager().save();
	manager().load();
	ASSERT_TRUE(manager().start());
	WsClient s2;
	ASSERT_TRUE(s2.open(port));
	ASSERT_EQ(200, s2.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);

	auto restored = s2.call("GET", "histories/strings/search_pattern");
	ASSERT_EQ(2u, restored["data"].size());
	EXPECT_EQ("one", restored["data"][0]);

	EXPECT_EQ(204, s2.call("DELETE", "histories/strings/search_pattern")["code"]);
	EXPECT_TRUE(s2.call("GET", "histories/strings/search_pattern")["data"].empty());

	// A hub that connects is a recent hub.
	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	client->emulateCommand("$MyINFO $ALL alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$1234567$");
	client->emulateCommand("$To: me From: alice $<alice> psst");
	EXPECT_TRUE(waitUntil([&] { return !s2.call("GET", "histories/sessions/private_chat/10")["data"].empty(); }));
	auto chats = s2.call("GET", "histories/sessions/private_chat/10");
	ASSERT_EQ(1u, chats["data"].size());
	EXPECT_EQ("alice", chats["data"][0]["name"]);
	EXPECT_EQ("alice", chats["data"][0]["user"]["nicks"]);

	auto search = s2.call("POST", "histories/sessions/private_chat/search", { { "pattern", "ALI" }, { "max_results", 5 } });
	ASSERT_EQ(200, search["code"]);
	EXPECT_EQ(1u, search["data"].size());
	search = s2.call("POST", "histories/sessions/private_chat/search", { { "pattern", "zzz" }, { "max_results", 5 } });
	EXPECT_TRUE(search["data"].empty());

	EXPECT_EQ(204, s2.call("DELETE", "histories/sessions/private_chat")["code"]);
	EXPECT_TRUE(s2.call("GET", "histories/sessions/private_chat/10")["data"].empty());
	EXPECT_EQ(400, s2.call("GET", "histories/sessions/nonsense/10")["code"]);

	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, favorite_hubs_are_listed_edited_and_follow_their_hub) {
	addUser("viewer", "viewer-password", { "favorite_hubs_view" });
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	for(auto name: { "favorite_hub_created", "favorite_hub_updated", "favorite_hub_removed" }) {
		ASSERT_EQ(204, s.call("POST", string("favorite_hubs/listeners/") + name)["code"]);
	}

	EXPECT_TRUE(s.call("GET", "favorite_hubs/0/50")["data"].empty());

	// A favorite needs a name and an address.
	auto missing = s.call("POST", "favorite_hubs", { { "name", "Test" } });
	EXPECT_EQ(422, missing["code"]);
	EXPECT_EQ("hub_url", missing["error"]["field"]);
	EXPECT_EQ(422, s.call("POST", "favorite_hubs", { { "hub_url", "dchub://127.0.0.1:1" } })["code"]);
	EXPECT_EQ(422, s.call("POST", "favorite_hubs", { { "name", "Test" }, { "hub_url", "dchub://127.0.0.1:1" }, { "show_joins", "yes" } })["code"]);
	EXPECT_EQ(422, s.call("POST", "favorite_hubs", { { "name", "Test" }, { "hub_url", "dchub://127.0.0.1:1" }, { "connection_mode_v4", 77 } })["code"]);

	auto created = s.call("POST", "favorite_hubs", { { "name", "Test" }, { "hub_url", "dchub://127.0.0.1:1" }, { "nick", "tester" }, { "hub_description", "A hub" }, { "password", "secret" } });
	ASSERT_EQ(200, created["code"]) << created.dump();
	const int id = created["data"]["id"];
	EXPECT_EQ("Test", created["data"]["name"]);
	EXPECT_EQ("dchub://127.0.0.1:1", created["data"]["hub_url"]);
	EXPECT_EQ("tester", created["data"]["nick"]);
	EXPECT_TRUE(created["data"]["has_password"].get<bool>());
	EXPECT_FALSE(created["data"]["auto_connect"].get<bool>());
	EXPECT_TRUE(created["data"]["show_joins"].is_null());
	EXPECT_TRUE(created["data"]["connection_mode_v4"].is_null());
	EXPECT_EQ(0, created["data"]["connect_state"]["id"]);

	auto ev = s.event("favorite_hub_created");
	ASSERT_FALSE(ev.is_null());
	EXPECT_EQ(id, ev["data"]["id"]);

	// The same address again is a clash.
	auto dup = s.call("POST", "favorite_hubs", { { "name", "Other" }, { "hub_url", "dchub://127.0.0.1:1" } });
	EXPECT_EQ(422, dup["code"]);
	EXPECT_EQ("hub_url", dup["error"]["field"]);

	const string path = "favorite_hubs/" + std::to_string(id);
	EXPECT_EQ(200, s.call("GET", path)["code"]);
	EXPECT_EQ(404, s.call("GET", "favorite_hubs/99999")["code"]);
	auto list = s.call("GET", "favorite_hubs/0/50");
	ASSERT_EQ(1u, list["data"].size());
	EXPECT_EQ(id, list["data"][0]["id"]);

	// Changing some settings leaves the others; null puts a setting back to the default.
	auto patched = s.call("PATCH", path, { { "nick", "other" }, { "show_joins", true }, { "connection_mode_v4", 2 }, { "auto_connect", true } });
	ASSERT_EQ(200, patched["code"]) << patched.dump();
	EXPECT_EQ("other", patched["data"]["nick"]);
	EXPECT_EQ("Test", patched["data"]["name"]);
	EXPECT_TRUE(patched["data"]["show_joins"].get<bool>());
	EXPECT_EQ(2, patched["data"]["connection_mode_v4"]);
	EXPECT_TRUE(patched["data"]["has_password"].get<bool>());
	auto updated = s.event("favorite_hub_updated");
	ASSERT_FALSE(updated.is_null());
	EXPECT_EQ("other", updated["data"]["nick"]);

	patched = s.call("PATCH", path, { { "show_joins", nullptr }, { "password", "" } });
	ASSERT_EQ(200, patched["code"]);
	EXPECT_TRUE(patched["data"]["show_joins"].is_null());
	EXPECT_FALSE(patched["data"]["has_password"].get<bool>());
	EXPECT_EQ(422, s.call("PATCH", path, { { "name", "" } })["code"]);
	EXPECT_EQ(404, s.call("PATCH", "favorite_hubs/99999", { { "nick", "x" } })["code"]);
	EXPECT_EQ(422, s.call("PATCH", path, { { "share_profile", 5 } })["code"]);

	// A second favorite can't take the first one's address.
	auto second = s.call("POST", "favorite_hubs", { { "name", "Second" }, { "hub_url", "dchub://127.0.0.1:2" } });
	ASSERT_EQ(200, second["code"]);
	const string secondPath = "favorite_hubs/" + std::to_string(second["data"]["id"].get<int>());
	EXPECT_EQ(422, s.call("PATCH", secondPath, { { "hub_url", "dchub://127.0.0.1:1" } })["code"]);
	EXPECT_EQ(200, s.call("PATCH", secondPath, { { "hub_url", "dchub://127.0.0.1:2" } })["code"]);

	// A hub opened at the favorite's address knows the favorite and the favorite knows the hub.
	auto hub = s.call("POST", "hubs", { { "hub_url", "dchub://127.0.0.1:1" } });
	ASSERT_EQ(200, hub["code"]);
	EXPECT_EQ(id, hub["data"]["favorite_hub"]);
	const int hubId = hub["data"]["id"];
	const auto stateSeen = [&] {
		// Connecting at first; the refused connection ends it.
		auto f = s.call("GET", path);
		return f["data"]["connect_state"]["current_hub_id"].get<int>() == hubId || f["data"]["connect_state"]["id"].get<int>() == 0;
	};
	EXPECT_TRUE(waitUntil(stateSeen));
	EXPECT_EQ(204, s.call("DELETE", "hubs/" + std::to_string(hubId))["code"]);

	// A viewer can read the favorites but not change them.
	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(200, http(h, "GET", "/api/v1/" + path, "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "DELETE", "/api/v1/" + path, "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "PATCH", "/api/v1/" + path, "{}", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/favorite_hubs", "{}", bearer(viewer)).status);

	EXPECT_EQ(204, s.call("DELETE", path)["code"]);
	auto removed = s.event("favorite_hub_removed");
	ASSERT_FALSE(removed.is_null());
	EXPECT_EQ(id, removed["data"]["id"]);
	EXPECT_EQ(404, s.call("GET", path)["code"]);
	EXPECT_EQ(404, s.call("DELETE", path)["code"]);
	EXPECT_EQ(1u, s.call("GET", "favorite_hubs/0/50")["data"].size());
}

TEST_F(webhubs, filesystem_and_favorite_directories) {
	addUser("viewer", "viewer-password", { "settings_view" });
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);

	// The filesystem
	const auto dir = base / "browse";
	std::filesystem::create_directories(dir / "sub");
	{ std::ofstream(dir / "file.mp3") << "12345"; }
	const string dirText = dir.u8string();

	auto listing = s.call("POST", "filesystem/list_items", { { "path", dirText } });
	ASSERT_EQ(200, listing["code"]) << listing.dump();
	ASSERT_EQ(2u, listing["data"].size());
	bool sawFile = false, sawFolder = false;
	for(const auto& item: listing["data"]) {
		if(item["name"] == "file.mp3") {
			sawFile = true;
			EXPECT_EQ("file", item["type"]["id"]);
			EXPECT_EQ("audio", item["type"]["content_type"]);
			EXPECT_EQ("mp3", item["type"]["str"]);
			EXPECT_EQ(5, item["size"]);
		} else if(item["name"] == "sub") {
			sawFolder = true;
			EXPECT_EQ("directory", item["type"]["id"]);
		}
	}
	EXPECT_TRUE(sawFile && sawFolder);

	auto folders = s.call("POST", "filesystem/list_items", { { "path", dirText }, { "directories_only", true } });
	ASSERT_EQ(1u, folders["data"].size());
	EXPECT_EQ("sub", folders["data"][0]["name"]);
	EXPECT_EQ(400, s.call("POST", "filesystem/list_items", { { "path", (dir / "nothing").u8string() } })["code"]);
	auto drives = s.call("POST", "filesystem/list_items", { { "path", "" } });
	EXPECT_EQ(200, drives["code"]);
	EXPECT_FALSE(drives["data"].empty());

	const string made = (dir / "made" / "deeper").u8string();
	EXPECT_EQ(204, s.call("POST", "filesystem/directory", { { "path", made } })["code"]);
	EXPECT_TRUE(std::filesystem::is_directory(dir / "made" / "deeper"));
	EXPECT_EQ(400, s.call("POST", "filesystem/directory", { { "path", made } })["code"]);
	EXPECT_EQ(422, s.call("POST", "filesystem/directory", { { "path", "relative" } })["code"]);

	auto disk = s.call("POST", "filesystem/disk_info", { { "paths", json::array({ dirText, (dir / "not" / "yet").u8string() }) } });
	ASSERT_EQ(200, disk["code"]);
	ASSERT_EQ(2u, disk["data"].size());
	EXPECT_GT(disk["data"][0]["total_space"].get<int64_t>(), 0);
	EXPECT_GT(disk["data"][1]["total_space"].get<int64_t>(), 0);

	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(403, http(h, "POST", "/api/v1/filesystem/list_items", json({ { "path", dirText } }).dump(), bearer(viewer)).status);

	// Favorite directories
	ASSERT_EQ(204, s.call("POST", "favorite_directories/listeners/favorite_directories_updated")["code"]);
	EXPECT_TRUE(s.call("GET", "favorite_directories")["data"].empty());

	const string favPath = (dir / "downloads").u8string();
	auto added = s.call("POST", "favorite_directories", { { "path", favPath }, { "name", "Movies" } });
	ASSERT_EQ(200, added["code"]) << added.dump();
	const string id = added["data"]["id"];
	EXPECT_EQ("Movies", added["data"]["name"]);
	EXPECT_EQ(39u, id.size());
	auto ev = s.event("favorite_directories_updated");
	ASSERT_FALSE(ev.is_null());
	EXPECT_EQ(1u, ev["data"].size());

	auto dupPath = s.call("POST", "favorite_directories", { { "path", favPath }, { "name", "Other" } });
	EXPECT_EQ(422, dupPath["code"]);
	EXPECT_EQ("path", dupPath["error"]["field"]);
	auto dupName = s.call("POST", "favorite_directories", { { "path", (dir / "elsewhere").u8string() }, { "name", "movies" } });
	EXPECT_EQ(422, dupName["code"]);
	EXPECT_EQ("name", dupName["error"]["field"]);
	EXPECT_EQ(422, s.call("POST", "favorite_directories", { { "path", "relative" } })["code"]);

	auto list = s.call("GET", "favorite_directories");
	ASSERT_EQ(1u, list["data"].size());
	EXPECT_EQ(id, list["data"][0]["id"]);
	auto grouped = s.call("GET", "favorite_directories/grouped_paths");
	ASSERT_EQ(1u, grouped["data"].size());
	EXPECT_EQ("Movies", grouped["data"][0]["name"]);
	EXPECT_EQ(1u, grouped["data"][0]["paths"].size());

	EXPECT_EQ(200, s.call("GET", "favorite_directories/" + id)["code"]);
	EXPECT_EQ(404, s.call("GET", "favorite_directories/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA")["code"]);
	auto renamed = s.call("PATCH", "favorite_directories/" + id, { { "name", "Films" } });
	ASSERT_EQ(200, renamed["code"]);
	EXPECT_EQ("Films", renamed["data"]["name"]);
	EXPECT_EQ("Films", s.call("GET", "favorite_directories/" + id)["data"]["name"]);

	EXPECT_EQ(204, s.call("DELETE", "favorite_directories/" + id)["code"]);
	EXPECT_TRUE(s.call("GET", "favorite_directories")["data"].empty());
	EXPECT_EQ(404, s.call("DELETE", "favorite_directories/" + id)["code"]);

	// Anyone can read them, only settings editors can change them.
	EXPECT_EQ(200, http(h, "GET", "/api/v1/favorite_directories", "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/favorite_directories", json({ { "path", favPath } }).dump(), bearer(viewer)).status);
}

TEST_F(webhubs, hash_status_pause_and_maintenance) {
	addUser("viewer", "viewer-password", { "share_view" });
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	for(auto name: { "hash_database_status", "hash_statistics" }) {
		ASSERT_EQ(204, s.call("POST", string("hash/listeners/") + name)["code"]);
	}

	auto status = s.call("GET", "hash/database_status");
	ASSERT_EQ(200, status["code"]);
	EXPECT_FALSE(status["data"]["maintenance_running"].get<bool>());
	EXPECT_TRUE(status["data"].contains("file_index_size"));

	auto stats = s.call("GET", "hash/stats");
	ASSERT_EQ(200, stats["code"]);
	EXPECT_EQ(0, stats["data"]["hash_files_left"]);
	EXPECT_FALSE(stats["data"]["pause_forced"].get<bool>());
	EXPECT_TRUE(stats["data"].contains("max_hash_speed"));

	EXPECT_EQ(204, s.call("POST", "hash/pause")["code"]);
	EXPECT_TRUE(s.call("GET", "hash/stats")["data"]["pause_forced"].get<bool>());
	// Pausing twice is no more than once; one resume ends it.
	EXPECT_EQ(204, s.call("POST", "hash/pause")["code"]);
	EXPECT_EQ(204, s.call("POST", "hash/resume")["code"]);
	EXPECT_FALSE(s.call("GET", "hash/stats")["data"]["pause_forced"].get<bool>());
	auto statsEvent = s.event("hash_statistics");
	ASSERT_FALSE(statsEvent.is_null());
	EXPECT_TRUE(statsEvent["data"].contains("pause_forced"));

	EXPECT_EQ(422, s.call("POST", "hash/optimize_database", json::object())["code"]);
	EXPECT_EQ(204, s.call("POST", "hash/optimize_database", { { "verify", false } })["code"]);
	EXPECT_TRUE(waitUntil([&] { return !s.call("GET", "hash/database_status")["data"]["maintenance_running"].get<bool>(); }, 15000));
	auto dbEvent = s.event("hash_database_status");
	EXPECT_FALSE(dbEvent.is_null());

	EXPECT_EQ(501, s.call("POST", "hash/stop")["code"]);
	EXPECT_EQ(501, s.call("POST", "hash/rename_path", { { "old_path", "a" }, { "new_path", "b" } })["code"]);

	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(200, http(h, "GET", "/api/v1/hash/stats", "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/hash/pause", "", bearer(viewer)).status);
}

TEST_F(webhubs, transfers_follow_the_connections) {
	addUser("viewer", "viewer-password", { "settings_view" });
	ConnectionManager::newInstance();
	// Must go before the timers and the server whatever way the test ends.
	std::shared_ptr<void> connections(nullptr, [](void*) {
		WebServerManager::getInstance()->stop();
		ConnectionManager::deleteInstance();
	});
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	for(auto name: { "transfer_added", "transfer_updated", "transfer_removed", "transfer_failed", "transfer_statistics" }) {
		ASSERT_EQ(204, s.call("POST", string("transfers/listeners/") + name)["code"]);
	}

	EXPECT_TRUE(s.call("GET", "transfers")["data"].empty());
	auto stats = s.call("GET", "transfers/stats");
	ASSERT_EQ(200, stats["code"]);
	EXPECT_EQ(0, stats["data"]["uploads"]);
	EXPECT_EQ(0, stats["data"]["downloads"]);
	auto bytes = s.call("GET", "transfers/transferred_bytes");
	ASSERT_EQ(200, bytes["code"]);
	EXPECT_TRUE(bytes["data"].contains("session_downloaded"));
	EXPECT_EQ(200, s.call("GET", "transfers/tranferred_bytes")["code"]);

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	client->emulateCommand("$MyINFO $ALL alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$1234567$");
	auto alice = ClientManager::getInstance()->findLegacyUser("alice");
	ASSERT_TRUE(alice.user);

	// A connection waiting to be made is a waiting transfer.
	ConnectionQueueItem cqi(HintedUser(alice.user, "dchub://127.0.0.1:1"), CONNECTION_TYPE_DOWNLOAD, "tok1");
	ConnectionManager::getInstance()->fire(ConnectionManagerListener::Added(), &cqi);

	auto added = s.event("transfer_added");
	ASSERT_FALSE(added.is_null());
	const int id = added["data"]["id"];
	EXPECT_TRUE(added["data"]["download"].get<bool>());
	EXPECT_EQ("waiting", added["data"]["status"]["id"]);
	EXPECT_EQ("Connecting", added["data"]["status"]["str"]);
	EXPECT_EQ("alice", added["data"]["user"]["nicks"]);
	EXPECT_TRUE(added["data"]["queue_file_id"].is_null());

	auto list = s.call("GET", "transfers");
	ASSERT_EQ(1u, list["data"].size());
	EXPECT_EQ(id, list["data"][0]["id"]);
	EXPECT_EQ(200, s.call("GET", "transfers/" + std::to_string(id))["code"]);
	EXPECT_EQ(404, s.call("GET", "transfers/99999")["code"]);

	// A failed connection keeps its place and says why.
	cqi.setLastError("No route");
	ConnectionManager::getInstance()->fire(ConnectionManagerListener::Failed(), &cqi, string("No route"));
	auto updated = s.event("transfer_updated");
	ASSERT_FALSE(updated.is_null());
	EXPECT_EQ(id, updated["data"]["id"]);
	EXPECT_EQ("failed", updated["data"]["status"]["id"]);
	auto failed = s.event("transfer_failed");
	ASSERT_FALSE(failed.is_null());
	EXPECT_EQ("failed", failed["data"]["status"]["id"]);
	EXPECT_EQ("No route", failed["data"]["status"]["str"]);

	// Retrying puts it back to waiting.
	cqi.setState(ConnectionQueueItem::CONNECTING);
	ConnectionManager::getInstance()->fire(ConnectionManagerListener::StatusChanged(), &cqi);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "transfers/" + std::to_string(id))["data"]["status"]["str"] == "Connecting"; }));

	// Private connections aren't transfers.
	ConnectionQueueItem pm(HintedUser(alice.user, "dchub://127.0.0.1:1"), CONNECTION_TYPE_PM, "tok2");
	ConnectionManager::getInstance()->fire(ConnectionManagerListener::Added(), &pm);

	// Forcing and disconnecting work on a known transfer, and are refused for a missing one.
	EXPECT_EQ(204, s.call("POST", "transfers/" + std::to_string(id) + "/force")["code"]);
	EXPECT_EQ(204, s.call("POST", "transfers/" + std::to_string(id) + "/disconnect")["code"]);
	EXPECT_EQ(404, s.call("POST", "transfers/99999/force")["code"]);
	EXPECT_EQ(1u, s.call("GET", "transfers")["data"].size());

	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(403, http(h, "GET", "/api/v1/transfers", "", bearer(viewer)).status);

	ConnectionManager::getInstance()->fire(ConnectionManagerListener::Removed(), &cqi);
	auto removed = s.event("transfer_removed");
	ASSERT_FALSE(removed.is_null());
	EXPECT_EQ(id, removed["data"]["id"]);
	EXPECT_TRUE(s.call("GET", "transfers")["data"].empty());

	ClientManager::getInstance()->putClient(client);
}

// A refresh of one folder replaces what it had; it used to add every file again under a new name.
TEST_F(webhubs, refreshing_a_shared_folder_does_not_duplicate_its_files) {
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);

	// Two folders shared under one name, and one under its own.
	const auto write = [&](const char* folder, const char* name, const char* data) {
		std::filesystem::create_directories(base / folder / "sub");
		std::ofstream(base / folder / "sub" / name) << data;
		return (base / folder).u8string() + PATH_SEPARATOR;
	};
	const string one = write("one", "a.txt", "first");
	const string two = write("two", "b.txt", "second file");
	const string three = write("three", "c.txt", "the third file");
	ASSERT_EQ(200, s.call("POST", "share_roots", { { "path", one }, { "virtual_name", "Both" } })["code"]);
	ASSERT_EQ(200, s.call("POST", "share_roots", { { "path", two }, { "virtual_name", "Both" } })["code"]);
	ASSERT_EQ(200, s.call("POST", "share_roots", { { "path", three }, { "virtual_name", "Alone" } })["code"]);

	// The names of the files in the own file list, once it has the wanted number of them.
	const auto listed = [&](size_t wanted) {
		std::set<string> names;
		waitUntil([&] {
			names.clear();
			size_t count = 0;
			auto own = s.call("POST", "filelists/self", json::object());
			if(own["code"] != 200) {
				return false;
			}
			const string path = "filelists/" + own["data"]["id"].get<string>();
			waitUntil([&] { return s.call("GET", path)["data"]["state"]["id"] == "loaded"; }, 10000);
			for(const char* folder: { "/Both/sub/", "/Alone/sub/" }) {
				if(s.call("POST", path + "/directory", { { "list_path", folder } })["code"] != 204) {
					continue;
				}
				waitUntil([&] { return s.call("GET", path)["data"]["location"]["path"] == folder; });
				auto items = s.call("GET", path + "/items/0/50")["data"]["items"];
				for(const auto& item: items) {
					names.insert(item["name"].get<string>());
					++count;
				}
			}
			s.call("DELETE", path);
			return count == wanted && s.call("GET", "share/refresh/tasks")["data"].empty();
		}, 20000);
		return names;
	};

	const auto refresh = [&](const string& path) {
		EXPECT_EQ(200, s.call("POST", "share/refresh/paths", { { "paths", json::array({ path }) } })["code"]);
		EXPECT_TRUE(waitUntil([&] { return s.call("GET", "share/refresh/tasks")["data"].empty() && !ShareManager::getInstance()->hasPendingDirectories(); }, 10000));
	};

	EXPECT_TRUE(waitUntil([&] { return !ShareManager::getInstance()->hasPendingDirectories(); }, 10000));
	// The list can be cached while the files are hashed; a refresh rebuilds it.
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "share/stats")["data"]["total_size"] == 30; }, 10000));
	refresh(one);
	refresh(one);
	refresh(three);
	EXPECT_EQ((std::set<string> { "a.txt", "b.txt", "c.txt" }), listed(3));

	// What was added or deleted shows up.
	std::filesystem::remove(base / "one" / "sub" / "a.txt");
	write("one", "d.txt", "a new one");
	refresh(one);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "share/stats")["data"]["total_size"] == 34; }, 10000));
	refresh(two);
	EXPECT_EQ((std::set<string> { "b.txt", "c.txt", "d.txt" }), listed(3));
}

TEST_F(webhubs, share_roots_profiles_and_lookups) {
	addUser("viewer", "viewer-password", { "share_view" });
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	for(auto name: { "share_root_created", "share_root_updated", "share_root_removed" }) {
		ASSERT_EQ(204, s.call("POST", string("share_roots/listeners/") + name)["code"]);
	}
	for(auto name: { "share_refresh_started", "share_refresh_completed" }) {
		ASSERT_EQ(204, s.call("POST", string("share/listeners/") + name)["code"]);
	}

	const auto root = base / "shared";
	std::filesystem::create_directories(root / "Music" / "Rock");
	{ std::ofstream(root / "Music" / "Rock" / "a.mp3") << "audio data"; }
	{ std::ofstream(root / "Music" / "b.txt") << "some text"; }
	const string rootPath = root.u8string() + PATH_SEPARATOR;

	EXPECT_TRUE(s.call("GET", "share_roots")["data"].empty());

	EXPECT_EQ(422, s.call("POST", "share_roots", { { "path", "relative" } })["code"]);
	auto missing = s.call("POST", "share_roots", { { "path", (root / "nothing").u8string() } });
	EXPECT_EQ(422, missing["code"]);
	EXPECT_EQ("path", missing["error"]["field"]);
	auto badProfile = s.call("POST", "share_roots", { { "path", rootPath }, { "profiles", json::array({ 7 }) } });
	EXPECT_EQ(422, badProfile["code"]);
	EXPECT_EQ("profiles", badProfile["error"]["field"]);

	auto added = s.call("POST", "share_roots", { { "path", rootPath }, { "virtual_name", "Stuff" } });
	ASSERT_EQ(200, added["code"]) << added.dump();
	const string id = added["data"]["id"];
	EXPECT_EQ(39u, id.size());
	EXPECT_EQ("Stuff", added["data"]["virtual_name"]);
	EXPECT_EQ(rootPath, added["data"]["path"]);
	EXPECT_EQ(0, added["data"]["profiles"][0]["id"]);
	auto created = s.event("share_root_created");
	ASSERT_FALSE(created.is_null());
	EXPECT_EQ(id, created["data"]["id"]);

	// The scan ends: the root says so.
	bool scanned = false;
	for(int i = 0; i < 20 && !scanned; ++i) {
		auto e = s.event("share_root_updated");
		if(e.is_null()) {
			break;
		}
		scanned = e["data"]["status"]["id"] == "normal" && e["data"]["last_refresh_time"].get<int64_t>() > 0;
	}
	EXPECT_TRUE(scanned);

	auto dupe = s.call("POST", "share_roots", { { "path", rootPath }, { "virtual_name", "Again" } });
	EXPECT_EQ(422, dupe["code"]);
	EXPECT_EQ("path", dupe["error"]["field"]);

	auto list = s.call("GET", "share_roots");
	ASSERT_EQ(1u, list["data"].size());
	EXPECT_EQ(id, list["data"][0]["id"]);
	auto one = s.call("GET", "share_roots/" + id);
	ASSERT_EQ(200, one["code"]);
	EXPECT_EQ("normal", one["data"]["status"]["id"]);
	EXPECT_EQ(404, s.call("GET", "share_roots/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA")["code"]);

	// Hashing finishes: the share has its files.
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "share/stats")["data"]["unique_file_count"].get<int>() == 2; }, 15000));
	auto stats = s.call("GET", "share/stats");
	ASSERT_EQ(200, stats["code"]);
	EXPECT_EQ(2, stats["data"]["total_file_count"]);
	EXPECT_EQ(2, stats["data"]["total_directory_count"]);
	EXPECT_EQ(19, stats["data"]["total_size"]);
	EXPECT_EQ(1, stats["data"]["root_count"]);
	EXPECT_EQ(1, stats["data"]["profile_count"]);

	auto grouped = s.call("GET", "share/grouped_root_paths");
	ASSERT_EQ(1u, grouped["data"].size());
	EXPECT_EQ("Stuff", grouped["data"][0]["name"]);
	EXPECT_EQ(rootPath, grouped["data"][0]["paths"][0]);

	EXPECT_TRUE(s.call("POST", "share/check_path_shared", { { "path", (root / "Music" / "b.txt").u8string() } })["data"]["is_shared"].get<bool>());
	EXPECT_FALSE(s.call("POST", "share/check_path_shared", { { "path", (base / "elsewhere").u8string() } })["data"]["is_shared"].get<bool>());
	EXPECT_EQ(204, s.call("POST", "share/validate_path", { { "path", (root / "Music" / "b.txt").u8string() } })["code"]);
	EXPECT_EQ(417, s.call("POST", "share/validate_path", { { "path", root.parent_path().u8string() } })["code"]);
	EXPECT_EQ(404, s.call("POST", "share/validate_path", { { "path", (root / "nope.bin").u8string() } })["code"]);

	// Look things up by path and by hash.
	const string musicPath = (root / "Music").u8string() + PATH_SEPARATOR;
	auto dir = s.call("POST", "share/directories/by_real", { { "path", musicPath } });
	ASSERT_EQ(200, dir["code"]) << dir.dump();
	EXPECT_EQ("Music", dir["data"]["name"]);
	EXPECT_EQ("/Stuff/Music/", dir["data"]["virtual_path"]);
	EXPECT_EQ(19, dir["data"]["size"]);
	EXPECT_EQ("directory", dir["data"]["type"]["id"]);
	EXPECT_EQ(1, dir["data"]["type"]["files"]);
	EXPECT_EQ(1, dir["data"]["type"]["directories"]);
	EXPECT_EQ(422, s.call("POST", "share/directories/by_real", { { "path", (root / "Missing").u8string() } })["code"]);

	auto content = s.call("POST", "share/directories/by_real/content/0/10", { { "path", musicPath } });
	ASSERT_EQ(200, content["code"]) << content.dump();
	ASSERT_EQ(2u, content["data"].size());
	EXPECT_EQ("Rock", content["data"][0]["name"]);
	EXPECT_EQ("directory", content["data"][0]["type"]["id"]);
	EXPECT_EQ("b.txt", content["data"][1]["name"]);

	const string filePath = (root / "Music" / "Rock" / "a.mp3").u8string();
	auto file = s.call("POST", "share/files/by_real", { { "path", filePath } });
	ASSERT_EQ(200, file["code"]) << file.dump();
	EXPECT_EQ("a.mp3", file["data"]["name"]);
	EXPECT_EQ(10, file["data"]["size"]);
	EXPECT_EQ("/Stuff/Music/Rock/a.mp3", file["data"]["virtual_path"]);
	EXPECT_EQ("audio", file["data"]["type"]["content_type"]);
	const string tth = file["data"]["tth"];
	EXPECT_EQ(39u, tth.size());
	EXPECT_EQ(422, s.call("POST", "share/files/by_real", { { "path", (root / "Music" / "nope.mp3").u8string() } })["code"]);

	auto byHash = s.call("GET", "share/files/" + tth);
	ASSERT_EQ(200, byHash["code"]);
	ASSERT_EQ(1u, byHash["data"].size());
	EXPECT_EQ(filePath, byHash["data"][0]["path"]);
	auto dupeByHash = s.call("POST", "share/find_dupe_paths", { { "tth", tth } });
	ASSERT_EQ(1u, dupeByHash["data"].size());
	EXPECT_EQ(filePath, dupeByHash["data"][0]);
	auto dupeByName = s.call("POST", "share/find_dupe_paths", { { "path", "/Elsewhere/Rock/" } });
	ASSERT_EQ(200, dupeByName["code"]);
	ASSERT_EQ(1u, dupeByName["data"].size());
	EXPECT_EQ((root / "Music" / "Rock").u8string() + PATH_SEPARATOR, dupeByName["data"][0]);

	auto found = s.call("POST", "share/search", { { "query", { { "pattern", "b.txt" } } }, { "options", { { "max_results", 10 } } } });
	ASSERT_EQ(200, found["code"]) << found.dump();
	ASSERT_EQ(1u, found["data"].size());
	EXPECT_EQ("b.txt", found["data"][0]["name"]);
	EXPECT_EQ(9, found["data"][0]["size"]);
	EXPECT_EQ(400, s.call("POST", "share/search", { { "query", json::object() } })["code"]);

	// Refresh
	auto refreshed = s.call("POST", "share/refresh", json::object());
	ASSERT_EQ(200, refreshed["code"]) << refreshed.dump();
	EXPECT_TRUE(refreshed["data"]["result"] == "started" || refreshed["data"]["result"] == "queued");
	auto started = s.event("share_refresh_started");
	ASSERT_FALSE(started.is_null());
	EXPECT_TRUE(started["data"]["task"]["running"].get<bool>());
	auto completed = s.event("share_refresh_completed");
	ASSERT_FALSE(completed.is_null());
	EXPECT_TRUE(completed["data"].contains("results"));
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "share/refresh/tasks")["data"].empty(); }));

	EXPECT_EQ(200, s.call("POST", "share/refresh/paths", { { "paths", json::array({ musicPath }) } })["code"]);
	EXPECT_EQ(417, s.call("POST", "share/refresh/paths", { { "paths", json::array({ (base / "elsewhere").u8string() }) } })["code"]);
	EXPECT_EQ(200, s.call("POST", "share/refresh/virtual", { { "path", "/Stuff/" } })["code"]);
	EXPECT_EQ(400, s.call("DELETE", "share/refresh/tasks/12")["code"]);
	EXPECT_TRUE(waitUntil([&] { return !s.call("GET", "share_roots/" + id)["data"]["status"]["id"].is_null() && s.call("GET", "share_roots/" + id)["data"]["status"]["id"] == "normal"; }));
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "share/refresh/tasks")["data"].empty(); }));
	// A finished download whose file is in the share reads as shared; one outside it as completed.
	{
		const auto finish = [&](const string& directory) {
			auto added = s.call("POST", "queue/bundles/file", { { "target_directory", directory }, { "target_name", "copy.mp3" }, { "size", 10 }, { "tth", tth } });
			EXPECT_EQ(200, added["code"]) << added.dump();
			const string path = "queue/bundles/" + std::to_string(added["data"]["id"].get<int>());
			const string target = s.call("GET", path)["data"]["target"];
			QueueManager::getInstance()->lockedOperation([&](const QueueItem::StringMap& queue) {
				auto name = target;
				auto i = queue.find(&name);
				ASSERT_TRUE(i != queue.end());
				QueueManager::getInstance()->fire(QueueManagerListener::Finished(), i->second, Util::getFilePath(target), 0);
				QueueManager::getInstance()->fire(QueueManagerListener::Removed(), i->second);
			});
			EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["status"]["completed"] == true; }));
			return path;
		};

		const auto outside = finish((base / "elsewhere").u8string());
		const auto inside = finish(musicPath);
		TimerManager::getInstance()->fire(TimerManagerListener::Second(), 100000);
		EXPECT_TRUE(waitUntil([&] { return s.call("GET", inside)["data"]["status"]["id"] == "shared"; }));
		EXPECT_EQ("Shared", s.call("GET", inside)["data"]["status"]["str"]);
		EXPECT_EQ("completed", s.call("GET", outside)["data"]["status"]["id"]);
	}
	// With no refresh running there is nothing to stop (the stopping itself is tested with the share).
	EXPECT_EQ(204, s.call("DELETE", "share/refresh")["code"]);
	EXPECT_EQ(400, s.call("DELETE", "share/refresh/tasks/" + std::to_string(completed["data"]["task"]["id"].get<int>()))["code"]);

	// A favorite hub that shares only some folders makes a profile of its own (read only).
	{
		const string rootReal = s.call("GET", "share_roots/" + id)["data"]["path"];
		FavoriteHubEntry favorite;
		favorite.setServer("dchub://profile.example.invalid:411");
		favorite.setName("Profile hub");
		favorite.setShareDirectories({ rootReal });
		FavoriteManager::getInstance()->addFavorite(favorite);

		auto all = s.call("GET", "share_profiles");
		ASSERT_EQ(200, all["code"]) << all.dump();
		ASSERT_EQ(2u, all["data"].size());
		EXPECT_EQ(0, all["data"][0]["id"]);
		const int customId = all["data"][1]["id"];
		EXPECT_GT(customId, 0);
		EXPECT_FALSE(all["data"][1]["default"].get<bool>());
		EXPECT_EQ("Stuff", all["data"][1]["name"]);
		EXPECT_EQ(19, all["data"][1]["size"]);
		EXPECT_EQ(2, all["data"][1]["files"]);
		EXPECT_EQ(200, s.call("GET", "share_profiles/" + std::to_string(customId))["code"]);
		EXPECT_EQ(501, s.call("DELETE", "share_profiles/" + std::to_string(customId))["code"]);
		EXPECT_EQ(501, s.call("POST", "share_profiles/" + std::to_string(customId) + "/default")["code"]);

		// The folder is in both profiles; the same id every time
		auto root = s.call("GET", "share_roots/" + id);
		ASSERT_EQ(2u, root["data"]["profiles"].size());
		EXPECT_EQ(customId, root["data"]["profiles"][1]["id"]);
		EXPECT_EQ(200, s.call("PATCH", "share_roots/" + id, { { "profiles", json::array({ 0, customId }) } })["code"]);
		EXPECT_EQ(422, s.call("PATCH", "share_roots/" + id, { { "profiles", json::array({ customId + 1 }) } })["code"]);
		EXPECT_EQ(all["data"][1], s.call("GET", "share_profiles")["data"][1]);

		FavoriteManager::getInstance()->removeFavorite(FavoriteManager::getInstance()->getFavoriteHubEntry("dchub://profile.example.invalid:411"));
		EXPECT_EQ(1u, s.call("GET", "share_profiles")["data"].size());
		EXPECT_EQ(404, s.call("GET", "share_profiles/" + std::to_string(customId))["code"]);
	}

	// The own file list holds everything that is shared.
	{
		auto own = s.call("POST", "filelists/self", json::object());
		ASSERT_EQ(200, own["code"]) << own.dump();
		const string ownPath = "filelists/" + own["data"]["id"].get<string>();
		EXPECT_TRUE(waitUntil([&] { return s.call("GET", ownPath)["data"]["state"]["id"] == "loaded"; }, 10000));
		EXPECT_EQ(2, s.call("GET", ownPath)["data"]["total_files"]);
		EXPECT_EQ(19, s.call("GET", ownPath)["data"]["total_size"]);
		auto items = s.call("GET", ownPath + "/items/0/10");
		ASSERT_EQ(1u, items["data"]["items"].size()) << items.dump();
		EXPECT_EQ("Stuff", items["data"]["items"][0]["name"]);
		EXPECT_EQ(204, s.call("DELETE", ownPath)["code"]);
	}

	// Rename, then remove
	auto renamed = s.call("PATCH", "share_roots/" + id, { { "virtual_name", "Renamed" } });
	ASSERT_EQ(200, renamed["code"]) << renamed.dump();
	EXPECT_EQ("Renamed", renamed["data"]["virtual_name"]);
	EXPECT_EQ(422, s.call("PATCH", "share_roots/" + id, { { "virtual_name", "" } })["code"]);
	EXPECT_EQ("Renamed", s.call("GET", "share/grouped_root_paths")["data"][0]["name"]);
	EXPECT_EQ(204, s.call("DELETE", "share_roots/" + id)["code"]);
	auto removed = s.event("share_root_removed");
	ASSERT_FALSE(removed.is_null());
	EXPECT_EQ(id, removed["data"]["id"]);
	EXPECT_EQ(404, s.call("GET", "share_roots/" + id)["code"]);
	EXPECT_TRUE(s.call("GET", "share_roots")["data"].empty());
	EXPECT_EQ(404, s.call("DELETE", "share_roots/" + id)["code"]);

	// One profile, no exclusions, no temporary items
	auto profiles = s.call("GET", "share_profiles");
	ASSERT_EQ(1u, profiles["data"].size());
	EXPECT_EQ(0, profiles["data"][0]["id"]);
	EXPECT_TRUE(profiles["data"][0]["default"].get<bool>());
	EXPECT_EQ(200, s.call("GET", "share_profiles/0")["code"]);
	EXPECT_EQ(200, s.call("GET", "share_profiles/default")["code"]);
	EXPECT_EQ(404, s.call("GET", "share_profiles/1")["code"]);
	EXPECT_EQ(204, s.call("POST", "share_profiles/0/default")["code"]);
	EXPECT_EQ(501, s.call("POST", "share_profiles", { { "name", "Other" } })["code"]);
	EXPECT_EQ(501, s.call("DELETE", "share_profiles/0")["code"]);
	EXPECT_TRUE(s.call("GET", "share/excludes")["data"].empty());
	EXPECT_EQ(501, s.call("POST", "share/excludes/add", { { "path", rootPath } })["code"]);
	EXPECT_TRUE(s.call("GET", "share/temp_shares")["data"].empty());
	EXPECT_EQ(400, s.call("DELETE", "share/temp_shares/5")["code"]);

	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(200, http(h, "GET", "/api/v1/share_roots", "", bearer(viewer)).status);
	EXPECT_EQ(200, http(h, "GET", "/api/v1/share/stats", "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/share_roots", json({ { "path", rootPath } }).dump(), bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/share/refresh", "{}", bearer(viewer)).status);
}

namespace {
// A valid hash for tests: 39 base32 characters.
string testTTH(char first) { return string(1, first) + string(38, 'A'); }
}

TEST_F(webhubs, queue_bundles_files_priorities_and_events) {
	addUser("viewer", "viewer-password", { "queue_view" });
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	for(auto name: { "queue_bundle_added", "queue_bundle_removed", "queue_bundle_updated", "queue_file_added", "queue_file_removed", "queue_file_updated" }) {
		ASSERT_EQ(204, s.call("POST", string("queue/listeners/") + name)["code"]);
	}

	const auto dir = base / "downloads";
	std::filesystem::create_directories(dir);
	const string dirPath = dir.u8string();

	EXPECT_TRUE(s.call("GET", "queue/bundles/0/100")["data"].empty());
	EXPECT_TRUE(s.call("GET", "queue/files/" + testTTH('B'))["data"].empty());

	// A single file is a file bundle.
	EXPECT_EQ(422, s.call("POST", "queue/bundles/file", { { "target_directory", dirPath }, { "target_name", "one.bin" }, { "size", 1000 } })["code"]);
	EXPECT_EQ(422, s.call("POST", "queue/bundles/file", { { "target_directory", "relative" }, { "target_name", "one.bin" }, { "size", 1000 }, { "tth", testTTH('B') } })["code"]);
	auto added = s.call("POST", "queue/bundles/file", { { "target_directory", dirPath }, { "target_name", "one.bin" }, { "size", 1000 }, { "tth", testTTH('B') }, { "priority", 5 } });
	ASSERT_EQ(200, added["code"]) << added.dump();
	const int fileBundle = added["data"]["id"];
	EXPECT_FALSE(added["data"]["merged"].get<bool>());

	auto bundleEvent = s.event("queue_bundle_added");
	ASSERT_FALSE(bundleEvent.is_null());
	EXPECT_EQ(fileBundle, bundleEvent["data"]["id"]);
	EXPECT_EQ("one.bin", bundleEvent["data"]["name"]);
	auto fileEvent = s.event("queue_file_added");
	ASSERT_FALSE(fileEvent.is_null());
	const int fileId = fileEvent["data"]["id"];
	EXPECT_EQ(fileBundle, fileEvent["data"]["bundle"]);

	auto bundle = s.call("GET", "queue/bundles/" + std::to_string(fileBundle));
	ASSERT_EQ(200, bundle["code"]);
	EXPECT_EQ("file", bundle["data"]["type"]["id"]);
	EXPECT_EQ(1000, bundle["data"]["size"]);
	EXPECT_EQ(5, bundle["data"]["priority"]["id"]);
	EXPECT_EQ("High", bundle["data"]["priority"]["str"]);
	EXPECT_EQ("queued", bundle["data"]["status"]["id"]);
	EXPECT_EQ(0, bundle["data"]["sources"]["total"]);
	EXPECT_EQ(404, s.call("GET", "queue/bundles/99999")["code"]);

	// Files of a directory are one bundle with the folder's name.
	auto folder = s.call("POST", "queue/bundles/directory", { { "target_directory", dirPath }, { "target_name", "Folder" }, { "files", json::array({
		{ { "name", "a.bin" }, { "tth", testTTH('C') }, { "size", 100 } },
		{ { "name", "sub/b.bin" }, { "tth", testTTH('D') }, { "size", 200 } }
	}) } });
	ASSERT_EQ(200, folder["code"]) << folder.dump();
	EXPECT_EQ(2, folder["data"]["files_queued"]);
	EXPECT_EQ(0, folder["data"]["files_failed"]);
	const int folderBundle = folder["data"]["bundle"]["id"];
	EXPECT_NE(fileBundle, folderBundle);
	EXPECT_EQ(422, s.call("POST", "queue/bundles/directory", { { "target_directory", dirPath }, { "target_name", "Folder" }, { "files", json::array({ { { "name", "../x" }, { "tth", testTTH('E') }, { "size", 1 } } }) } })["code"]);

	auto folderBundleData = s.call("GET", "queue/bundles/" + std::to_string(folderBundle));
	ASSERT_EQ(200, folderBundleData["code"]);
	EXPECT_EQ("Folder", folderBundleData["data"]["name"]);
	EXPECT_EQ("directory", folderBundleData["data"]["type"]["id"]);
	EXPECT_EQ(300, folderBundleData["data"]["size"]);
	EXPECT_EQ(2u, s.call("GET", "queue/bundles/0/100")["data"].size());

	auto files = s.call("GET", "queue/bundles/" + std::to_string(folderBundle) + "/files/0/100");
	ASSERT_EQ(200, files["code"]);
	ASSERT_EQ(2u, files["data"].size());
	EXPECT_EQ("a.bin", files["data"][0]["name"]);
	EXPECT_EQ(string("sub") + PATH_SEPARATOR + "b.bin", files["data"][1]["name"]);
	EXPECT_EQ(folderBundle, files["data"][0]["bundle"]);

	// Lookups
	auto byTth = s.call("GET", "queue/files/" + testTTH('C'));
	ASSERT_EQ(200, byTth["code"]);
	ASSERT_EQ(1u, byTth["data"].size());
	EXPECT_EQ(folderBundle, byTth["data"][0]["bundle"]);
	const string aTarget = byTth["data"][0]["target"];
	auto dupes = s.call("POST", "queue/find_dupe_paths", { { "tth", testTTH('C') } });
	ASSERT_EQ(1u, dupes["data"].size());
	EXPECT_EQ(aTarget, dupes["data"][0]);
	auto queued = s.call("POST", "queue/check_path_queued", { { "path", aTarget } });
	ASSERT_EQ(200, queued["code"]);
	EXPECT_EQ(folderBundle, queued["data"]["bundle"]["id"]);
	EXPECT_TRUE(s.call("POST", "queue/check_path_queued", { { "path", dirPath + PATH_SEPARATOR + "nothing.bin" } })["data"]["bundle"].is_null());

	auto segments = s.call("GET", "queue/files/" + std::to_string(fileId) + "/segments");
	ASSERT_EQ(200, segments["code"]);
	EXPECT_TRUE(segments["data"]["done"].empty());
	EXPECT_TRUE(segments["data"]["running"].empty());
	EXPECT_GT(segments["data"]["block_size"].get<int64_t>(), 0);
	EXPECT_TRUE(s.call("GET", "queue/files/" + std::to_string(fileId) + "/sources")["data"].empty());

	// Priorities are set on the core and come back as events.
	while(!s.event("queue_bundle_updated", 100).is_null()) { }
	EXPECT_EQ(204, s.call("POST", "queue/bundles/" + std::to_string(folderBundle) + "/priority", { { "priority", 2 } })["code"]);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "queue/bundles/" + std::to_string(folderBundle))["data"]["priority"]["id"] == 2; }));
	auto updated = s.event("queue_bundle_updated");
	ASSERT_FALSE(updated.is_null());
	EXPECT_EQ(folderBundle, updated["data"]["id"]);
	EXPECT_EQ("Lowest", updated["data"]["priority"]["str"]);
	EXPECT_EQ(204, s.call("POST", "queue/files/" + std::to_string(fileId) + "/priority", { { "priority", 3 } })["code"]);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "queue/files/" + std::to_string(fileId))["data"]["priority"]["id"] == 3; }));
	EXPECT_EQ(204, s.call("POST", "queue/bundles/priority", { { "priority", 4 } })["code"]);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "queue/bundles/" + std::to_string(folderBundle))["data"]["priority"]["id"] == 4; }));
	EXPECT_EQ(404, s.call("POST", "queue/bundles/99999/priority", { { "priority", 3 } })["code"]);

	// Nothing to search with on a client that has no hubs.
	EXPECT_EQ(400, s.call("POST", "queue/bundles/" + std::to_string(fileBundle) + "/search")["code"]);
	EXPECT_EQ(412, s.call("POST", "queue/bundles/" + std::to_string(fileBundle) + "/share")["code"]);

	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(200, http(h, "GET", "/api/v1/queue/bundles/0/10", "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/queue/bundles/priority", json({ { "priority", 3 } }).dump(), bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/queue/bundles/file", "{}", bearer(viewer)).status);

	// A file that finished stays listed until it is removed or cleared.
	{
		const auto target = aTarget;
		QueueManager::getInstance()->lockedOperation([&](const QueueItem::StringMap& queue) {
			auto name = target;
			auto i = queue.find(&name);
			ASSERT_TRUE(i != queue.end());
			QueueManager::getInstance()->fire(QueueManagerListener::Finished(), i->second, Util::getFilePath(target), 0);
			QueueManager::getInstance()->fire(QueueManagerListener::Removed(), i->second);
		});
	}
	auto finished = s.call("GET", "queue/files/" + testTTH('C'));
	ASSERT_EQ(1u, finished["data"].size());
	EXPECT_EQ("completed", finished["data"][0]["status"]["id"]);
	EXPECT_EQ(100, finished["data"][0]["downloaded_bytes"]);

	auto cleared = s.call("POST", "queue/bundles/remove_completed");
	ASSERT_EQ(200, cleared["code"]);
	EXPECT_EQ(0, cleared["data"]["count"]);

	// A bundle whose only file finished is complete, and is cleared by remove_completed.
	const string oneTarget = s.call("GET", "queue/files/" + std::to_string(fileId))["data"]["target"];
	QueueManager::getInstance()->lockedOperation([&](const QueueItem::StringMap& queue) {
		auto name = oneTarget;
		auto i = queue.find(&name);
		ASSERT_TRUE(i != queue.end());
		QueueManager::getInstance()->fire(QueueManagerListener::Finished(), i->second, Util::getFilePath(oneTarget), 0);
		QueueManager::getInstance()->fire(QueueManagerListener::Removed(), i->second);
	});
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "queue/bundles/" + std::to_string(fileBundle))["data"]["status"]["id"] == "completed"; }));
	cleared = s.call("POST", "queue/bundles/remove_completed");
	ASSERT_EQ(200, cleared["code"]);
	EXPECT_EQ(1, cleared["data"]["count"]);
	auto removedFile = s.event("queue_file_removed");
	ASSERT_FALSE(removedFile.is_null());
	EXPECT_EQ(fileId, removedFile["data"]["id"]);
	auto removedBundle = s.event("queue_bundle_removed");
	ASSERT_FALSE(removedBundle.is_null());
	EXPECT_EQ(fileBundle, removedBundle["data"]["id"]);
	EXPECT_EQ(404, s.call("GET", "queue/bundles/" + std::to_string(fileBundle))["code"]);
	EXPECT_EQ(404, s.call("POST", "queue/files/" + std::to_string(fileId) + "/remove")["code"]);

	// Removing a file keeps the bundle while it has others; removing a bundle drops its files.
	const int aId = byTth["data"][0]["id"];
	EXPECT_EQ(204, s.call("POST", "queue/files/" + std::to_string(aId) + "/remove", { { "remove_finished", false } })["code"]);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "queue/files/" + testTTH('C'))["data"].empty(); }));
	EXPECT_EQ(200, s.call("GET", "queue/bundles/" + std::to_string(folderBundle))["code"]);
	EXPECT_EQ(1u, s.call("GET", "queue/bundles/" + std::to_string(folderBundle) + "/files/0/100")["data"].size());

	EXPECT_EQ(204, s.call("POST", "queue/bundles/" + std::to_string(folderBundle) + "/remove", { { "remove_finished", false } })["code"]);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "queue/bundles/0/100")["data"].empty(); }));
	EXPECT_TRUE(s.call("GET", "queue/files/" + testTTH('D'))["data"].empty());
	EXPECT_EQ(0, s.call("GET", "transfers/stats")["data"]["queued_bytes"]);
}

TEST_F(webhubs, search_instances_queries_results_and_types) {
	addUser("viewer", "viewer-password", { "queue_view" });
	ConnectionManager::newInstance();
	DownloadManager::newInstance();
	// Must go before the timers and the server whatever way the test ends.
	std::shared_ptr<void> connections(nullptr, [](void*) {
		WebServerManager::getInstance()->stop();
		DownloadManager::deleteInstance();
		ConnectionManager::deleteInstance();
	});
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	for(auto name: { "search_instance_created", "search_instance_removed", "search_types_updated" }) {
		ASSERT_EQ(204, s.call("POST", string("search/listeners/") + name)["code"]);
	}

	EXPECT_TRUE(s.call("GET", "search")["data"].empty());
	auto created = s.call("POST", "search", { { "expiration", 0 } });
	ASSERT_EQ(200, created["code"]) << created.dump();
	const int id = created["data"]["id"];
	const string path = "search/" + std::to_string(id);
	EXPECT_TRUE(created["data"]["expires_in"].is_null());
	EXPECT_EQ("session:", created["data"]["owner"].get<string>().substr(0, 8));
	EXPECT_EQ(0, created["data"]["result_count"]);
	EXPECT_TRUE(created["data"]["query"].is_null());
	auto createdEvent = s.event("search_instance_created");
	ASSERT_FALSE(createdEvent.is_null());
	EXPECT_EQ(id, createdEvent["data"]["id"]);
	EXPECT_EQ(1u, s.call("GET", "search")["data"].size());
	EXPECT_EQ(200, s.call("GET", path)["code"]);
	EXPECT_EQ(404, s.call("GET", "search/99999")["code"]);
	for(auto name: { "search_result_updated", "search_user_result", "search_hub_searches_queued", "search_hub_searches_sent" }) {
		ASSERT_EQ(204, s.call("POST", path + "/listeners/" + name)["code"]);
	}
	// Asked for on the module, an event comes from every search.
	ASSERT_EQ(204, s.call("POST", "search/listeners/search_result_added")["code"]);

	// Searches need something to look for, and hubs to look in.
	EXPECT_EQ(400, s.call("POST", path + "/hub_search", { { "query", { { "file_type", "any" } } } })["code"]);
	EXPECT_EQ(422, s.call("POST", path + "/hub_search", json::object())["code"]);
	EXPECT_EQ(400, s.call("POST", path + "/hub_search", { { "query", { { "pattern", "linux iso" }, { "file_type", "no such type" } } } })["code"]);
	auto noHubs = s.call("POST", path + "/hub_search", { { "query", { { "pattern", "linux iso" } } } });
	EXPECT_EQ(400, noHubs["code"]);
	EXPECT_NE(string::npos, noHubs["error"]["message"].get<string>().find("hubs"));

	// A hub that is connected
	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	client->emulateCommand("$MyINFO $ALL alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$1234567$");
	client->emulateCommand("$MyINFO $ALL bob some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$7654321$");
	client->fire(ClientListener::Connected(), client);
	auto alice = ClientManager::getInstance()->findLegacyUser("alice");
	auto bob = ClientManager::getInstance()->findLegacyUser("bob");
	ASSERT_TRUE(alice.user);
	ASSERT_TRUE(bob.user);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "hubs")["data"].size() == 1 && s.call("GET", "hubs")["data"][0]["connect_state"]["id"] == "connected"; }));

	auto sent = s.call("POST", path + "/hub_search", { { "query", { { "pattern", "linux iso -beta" }, { "min_size", 100 } } } });
	ASSERT_EQ(200, sent["code"]) << sent.dump();
	const string searchId = sent["data"]["search_id"];
	EXPECT_FALSE(searchId.empty());
	EXPECT_EQ(1, sent["data"]["queued_count"]);
	EXPECT_EQ("linux iso -beta", sent["data"]["query"]["pattern"]);
	EXPECT_EQ(100, sent["data"]["query"]["min_size"]);
	EXPECT_EQ("any", sent["data"]["query"]["file_type"]);
	auto queued = s.event("search_hub_searches_queued");
	ASSERT_FALSE(queued.is_null());
	EXPECT_EQ(id, queued["id"]);
	EXPECT_EQ(searchId, queued["data"]["search_id"]);
	auto sentEvent = s.event("search_hub_searches_sent", 8000);
	ASSERT_FALSE(sentEvent.is_null());
	EXPECT_EQ(1, sentEvent["data"]["sent"]);
	EXPECT_EQ(searchId, sentEvent["data"]["search_id"]);
	auto instance = s.call("GET", path);
	EXPECT_EQ(searchId, instance["data"]["current_search_id"]);
	EXPECT_EQ("linux iso -beta", instance["data"]["query"]["pattern"]);

	// Results: the ones for this search that fit the query are kept, and the same file from another user joins the first.
	const string tth = testTTH('E');
	auto result = [&](UserPtr user, const string& file, int64_t size, const string& token, SearchResult::Types type = SearchResult::TYPE_FILE) {
		SearchResultPtr sr(new SearchResult(HintedUser(user, "dchub://127.0.0.1:1"), type, 3, 2, size, file, "hub", "192.0.2.5",
			type == SearchResult::TYPE_FILE ? TTHValue(tth) : TTHValue(), token, Style()));
		SearchManager::getInstance()->fire(SearchManagerListener::SR(), sr);
	};
	result(alice.user, "Share\\Linux ISO\\linux iso v1.iso", 1000, "some other search");
	result(alice.user, "Share\\Linux ISO\\linux iso beta.iso", 1000, searchId);
	result(alice.user, "Share\\Linux ISO\\linux iso tiny.iso", 50, searchId);
	result(alice.user, "Share\\Docs\\readme.txt", 1000, searchId);
	result(alice.user, "Share\\Linux ISO\\linux iso v1.iso", 1000, searchId);
	auto added = s.event("search_result_added");
	ASSERT_FALSE(added.is_null());
	EXPECT_EQ(searchId, added["data"]["search_id"]);
	EXPECT_EQ(tth, added["data"]["result"]["id"]);
	EXPECT_EQ("linux iso v1.iso", added["data"]["result"]["name"]);
	EXPECT_EQ("/Share/Linux ISO/linux iso v1.iso", added["data"]["result"]["path"]);
	EXPECT_EQ(tth, added["data"]["result"]["tth"]);
	EXPECT_EQ(1000, added["data"]["result"]["size"]);
	EXPECT_EQ(1, added["data"]["result"]["hits"]);
	EXPECT_EQ("2/3", added["data"]["result"]["slots"]["str"]);
	EXPECT_EQ("file", added["data"]["result"]["type"]["id"]);
	EXPECT_EQ("alice", added["data"]["result"]["users"]["user"]["nicks"]);
	auto userResult = s.event("search_user_result");
	ASSERT_FALSE(userResult.is_null());
	EXPECT_EQ(tth, userResult["data"]["parent_id"]);
	EXPECT_EQ("192.0.2.5", userResult["data"]["result"]["ip"]["ip"]);
	EXPECT_EQ("alice", userResult["data"]["result"]["user"]["nicks"]);

	result(bob.user, "Music\\linux iso v1.iso", 1000, searchId);
	auto updated = s.event("search_result_updated");
	ASSERT_FALSE(updated.is_null());
	EXPECT_EQ(tth, updated["data"]["result"]["id"]);
	EXPECT_EQ(2, updated["data"]["result"]["hits"]);
	EXPECT_EQ("4/6", updated["data"]["result"]["slots"]["str"]);

	// A directory of its own, found by name
	result(alice.user, "Share\\Linux ISO\\", 0, searchId, SearchResult::TYPE_DIRECTORY);
	auto dirAdded = s.event("search_result_added");
	ASSERT_FALSE(dirAdded.is_null());
	EXPECT_EQ("Linux ISO", dirAdded["data"]["result"]["name"]);
	EXPECT_EQ("directory", dirAdded["data"]["result"]["type"]["id"]);
	EXPECT_EQ("/Share/Linux ISO/", dirAdded["data"]["result"]["path"]);
	const string dirId = dirAdded["data"]["result"]["id"];

	auto results = s.call("GET", path + "/results/0/10");
	ASSERT_EQ(200, results["code"]);
	ASSERT_EQ(2u, results["data"].size());
	EXPECT_EQ(2, s.call("GET", path)["data"]["result_count"]);
	auto one = s.call("GET", path + "/results/" + tth);
	ASSERT_EQ(200, one["code"]);
	EXPECT_EQ(2, one["data"]["hits"]);
	auto children = s.call("GET", path + "/results/" + tth + "/children");
	ASSERT_EQ(200, children["code"]);
	ASSERT_EQ(2u, children["data"].size());
	EXPECT_EQ(404, s.call("GET", path + "/results/" + testTTH('Q'))["code"]);
	EXPECT_EQ(404, s.call("GET", "search/99999/results/0/10")["code"]);
	EXPECT_EQ(501, s.call("POST", path + "/user_search", { { "user", { { "cid", alice.user->getCID().toBase32() }, { "hub_url", "dchub://127.0.0.1:1" } } }, { "query", { { "pattern", "a" } } } })["code"]);

	// Downloading a result queues the file with the users that have it as sources
	const auto downloadDir = base / "search-downloads";
	std::filesystem::create_directories(downloadDir);
	auto download = s.call("POST", path + "/results/" + tth + "/download", { { "target_directory", downloadDir.u8string() }, { "priority", 5 } });
	ASSERT_EQ(200, download["code"]) << download.dump();
	const int bundleId = download["data"]["bundle_info"]["id"];
	EXPECT_FALSE(download["data"]["bundle_info"]["merged"].get<bool>());
	auto bundle = s.call("GET", "queue/bundles/" + std::to_string(bundleId));
	ASSERT_EQ(200, bundle["code"]);
	EXPECT_EQ("linux iso v1.iso", bundle["data"]["name"]);
	EXPECT_EQ(5, bundle["data"]["priority"]["id"]);
	EXPECT_EQ(2, bundle["data"]["sources"]["total"]);
	EXPECT_EQ(422, s.call("POST", path + "/results/" + tth + "/download", { { "target_directory", "relative" } })["code"]);
	EXPECT_EQ(404, s.call("POST", path + "/results/" + testTTH('Q') + "/download", json::object())["code"]);
	// The result is a dupe of what is queued now
	auto queuedResult = s.call("GET", path + "/results/" + tth);
	EXPECT_TRUE(queuedResult["data"]["dupe"].is_null());
	auto dirDownload = s.call("POST", path + "/results/" + dirId + "/download", { { "target_directory", downloadDir.u8string() } });
	ASSERT_EQ(200, dirDownload["code"]) << dirDownload.dump();
	EXPECT_TRUE(dirDownload["data"]["directory_download_ids"].is_array());

	// A new search starts over
	EXPECT_EQ(200, s.call("POST", path + "/hub_search", { { "query", { { "pattern", "other" } } } })["code"]);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["result_count"] == 0; }));

	// Search types
	auto types = s.call("GET", "search/types");
	ASSERT_EQ(200, types["code"]);
	ASSERT_GE(types["data"].size(), 6u);
	EXPECT_EQ("audio", types["data"][0]["id"]);
	EXPECT_TRUE(types["data"][0]["default_type"].get<bool>());
	EXPECT_EQ(200, s.call("GET", "search/types/video")["code"]);
	EXPECT_EQ(404, s.call("GET", "search/types/nothing")["code"]);
	auto addedType = s.call("POST", "search/types", { { "name", "Pictures of cats" }, { "extensions", json::array({ "jpg", "png" }) } });
	ASSERT_EQ(200, addedType["code"]) << addedType.dump();
	EXPECT_EQ("Pictures of cats", addedType["data"]["name"]);
	EXPECT_FALSE(addedType["data"]["default_type"].get<bool>());
	const string typeId = addedType["data"]["id"];
	EXPECT_FALSE(s.event("search_types_updated").is_null());
	EXPECT_EQ(400, s.call("POST", "search/types", { { "name", "Pictures of cats" }, { "extensions", json::array({ "gif" }) } })["code"]);
	EXPECT_EQ(400, s.call("POST", "search/types", { { "name", "Audio" }, { "extensions", json::array({ "gif" }) } })["code"]);
	auto changed = s.call("PATCH", "search/types/" + typeId, { { "extensions", json::array({ "gif" }) } });
	ASSERT_EQ(200, changed["code"]);
	EXPECT_EQ(json::array({ "gif" }), changed["data"]["extensions"]);
	EXPECT_EQ(204, s.call("DELETE", "search/types/" + typeId)["code"]);
	EXPECT_EQ(404, s.call("GET", "search/types/" + typeId)["code"]);
	EXPECT_EQ(400, s.call("DELETE", "search/types/audio")["code"]);

	// A search by a type that is known
	EXPECT_EQ(200, s.call("POST", path + "/hub_search", { { "query", { { "pattern", "movie" }, { "file_type", "video" } } } })["code"]);

	// Permissions: searching needs its own, and the types can be read by anyone
	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(200, http(h, "GET", "/api/v1/search/types", "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/search", "{}", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/search/types", json({ { "name", "x" }, { "extensions", json::array({ "x" }) } }).dump(), bearer(viewer)).status);

	// Removing the search ends it; so does the end of the session that made it
	EXPECT_EQ(204, s.call("DELETE", path)["code"]);
	auto removed = s.event("search_instance_removed");
	ASSERT_FALSE(removed.is_null());
	EXPECT_EQ(id, removed["data"]["id"]);
	EXPECT_EQ(404, s.call("GET", path)["code"]);
	EXPECT_EQ(404, s.call("DELETE", path)["code"]);

	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, view_files_are_downloaded_listed_served_and_removed) {
	addUser("viewer", "viewer-password", { "view_file_view" });
	addUser("nobody", "nobody-password", { "queue_view" });
	ConnectionManager::newInstance();
	DownloadManager::newInstance();
	std::shared_ptr<void> connections(nullptr, [](void*) {
		WebServerManager::getInstance()->stop();
		DownloadManager::deleteInstance();
		ConnectionManager::deleteInstance();
	});
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	for(auto name: { "view_file_created", "view_file_added", "view_file_removed", "view_file_updated", "view_file_finished" }) {
		ASSERT_EQ(204, s.call("POST", string("view_files/listeners/") + name)["code"]);
	}

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	client->emulateCommand("$MyINFO $ALL alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$1234567$");
	client->fire(ClientListener::Connected(), client);
	auto alice = ClientManager::getInstance()->findLegacyUser("alice");
	ASSERT_TRUE(alice.user);
	const json user = { { "cid", alice.user->getCID().toBase32() }, { "hub_url", "dchub://127.0.0.1:1" } };

	EXPECT_TRUE(s.call("GET", "view_files")["data"].empty());
	EXPECT_EQ(422, s.call("POST", "view_files", json::object())["code"]);
	EXPECT_EQ(422, s.call("POST", "view_files", { { "tth", "short" }, { "name", "a.txt" }, { "size", 5 }, { "user", user } })["code"]);
	EXPECT_EQ(404, s.call("GET", "view_files/" + testTTH('V'))["code"]);
	// Nothing of that hash is shared
	EXPECT_EQ(400, s.call("POST", "view_files/" + testTTH('V'))["code"]);

	const string tth = testTTH('V');
	auto added = s.call("POST", "view_files", { { "tth", tth }, { "name", "notes.txt" }, { "size", 11 }, { "user", user }, { "text", true } });
	ASSERT_EQ(200, added["code"]) << added.dump();
	EXPECT_EQ(tth, added["data"]["id"]);
	EXPECT_EQ("notes.txt", added["data"]["name"]);
	EXPECT_TRUE(added["data"]["text"].get<bool>());
	EXPECT_FALSE(added["data"]["read"].get<bool>());
	EXPECT_FALSE(added["data"]["content_ready"].get<bool>());
	EXPECT_EQ("text/plain; charset=utf-8", added["data"]["mime_type"]);
	EXPECT_EQ("download_pending", added["data"]["download_state"]["id"]);
	EXPECT_EQ(tth, s.event("view_file_added")["data"]["id"]);
	EXPECT_EQ(tth, s.event("view_file_created")["data"]["id"]);
	EXPECT_EQ(400, s.call("POST", "view_files", { { "tth", tth }, { "name", "notes.txt" }, { "size", 11 }, { "user", user } })["code"]);
	ASSERT_EQ(1u, s.call("GET", "view_files")["data"].size());

	// The content is not there yet
	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto admin = token("admin", "secret-password");
	EXPECT_EQ(404, http(h, "GET", "/view/" + tth + "?auth_token=" + admin).status);

	// The queue finishes the download
	string target;
	QueueManager::getInstance()->lockedOperation([&](const QueueItem::StringMap& queue) {
		for(const auto& i: queue) {
			if(i.second->isSet(QueueItem::FLAG_CLIENT_VIEW)) {
				target = i.second->getTarget();
				File::ensureDirectory(target);
				{ std::ofstream(std::filesystem::u8path(target), std::ios::binary) << "hello world"; }
				QueueManager::getInstance()->fire(QueueManagerListener::Finished(), i.second, Util::getFilePath(target), 0);
				QueueManager::getInstance()->fire(QueueManagerListener::Removed(), i.second);
			}
		}
	});
	ASSERT_FALSE(target.empty());
	auto finished = s.event("view_file_finished");
	ASSERT_FALSE(finished.is_null());
	EXPECT_EQ(tth, finished["data"]["id"]);
	EXPECT_TRUE(finished["data"]["content_ready"].get<bool>());
	EXPECT_EQ("downloaded", finished["data"]["download_state"]["id"]);
	auto got = s.call("GET", "view_files/" + tth);
	ASSERT_EQ(200, got["code"]);
	EXPECT_TRUE(got["data"]["content_ready"].get<bool>());

	// ... and the content is served to whoever may view files
	auto content = http(h, "GET", "/view/" + tth + "?auth_token=" + admin);
	EXPECT_EQ(200, content.status);
	EXPECT_EQ("hello world", content.raw);
	EXPECT_NE(string::npos, content.head.find("text/plain"));
	auto part = http(h, "GET", "/view/" + tth + "?auth_token=" + admin, "", "Range: bytes=6-\r\n");
	EXPECT_EQ(206, part.status);
	EXPECT_EQ("world", part.raw);
	EXPECT_EQ(200, http(h, "GET", "/view/" + tth, "", bearer(admin)).status);
	EXPECT_EQ(200, http(h, "GET", "/view/" + tth + "?auth_token=" + token("viewer", "viewer-password")).status);
	EXPECT_EQ(401, http(h, "GET", "/view/" + tth).status);
	EXPECT_EQ(401, http(h, "GET", "/view/" + tth + "?auth_token=nonsense").status);
	EXPECT_EQ(401, http(h, "GET", "/view/" + tth + "?auth_token=" + token("nobody", "nobody-password")).status);
	EXPECT_EQ(400, http(h, "GET", "/view/not-a-hash?auth_token=" + admin).status);
	EXPECT_EQ(404, http(h, "GET", "/view/" + testTTH('Z') + "?auth_token=" + admin).status);
	EXPECT_EQ(405, http(h, "POST", "/view/" + tth + "?auth_token=" + admin).status);

	// Read marks
	EXPECT_EQ(204, s.call("POST", "view_files/" + tth + "/read")["code"]);
	auto readEvent = s.event("view_file_updated");
	ASSERT_FALSE(readEvent.is_null());
	EXPECT_TRUE(s.call("GET", "view_files/" + tth)["data"]["read"].get<bool>());

	// Closing the file removes it and its content
	EXPECT_EQ(404, s.call("DELETE", "view_files/" + testTTH('Q'))["code"]);
	EXPECT_EQ(204, s.call("DELETE", "view_files/" + tth)["code"]);
	auto removed = s.event("view_file_removed");
	ASSERT_FALSE(removed.is_null());
	EXPECT_EQ(tth, removed["data"]["id"]);
	EXPECT_TRUE(s.call("GET", "view_files")["data"].empty());
	EXPECT_EQ(404, http(h, "GET", "/view/" + tth + "?auth_token=" + admin).status);
	EXPECT_FALSE(std::filesystem::exists(std::filesystem::u8path(target)));

	// Permissions
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(200, http(h, "GET", "/api/v1/view_files", "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/view_files", "{}", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "DELETE", "/api/v1/view_files/" + tth, "", bearer(viewer)).status);

	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, filelists_are_opened_browsed_downloaded_from_and_closed) {
	addUser("viewer", "viewer-password", { "filelists_view" });
	ConnectionManager::newInstance();
	DownloadManager::newInstance();
	std::shared_ptr<void> connections(nullptr, [](void*) {
		WebServerManager::getInstance()->stop();
		DownloadManager::deleteInstance();
		ConnectionManager::deleteInstance();
	});
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	for(auto name: { "filelist_created", "filelist_removed", "filelist_directory_download_added", "filelist_directory_download_removed", "filelist_directory_download_processed", "filelist_updated" }) {
		ASSERT_EQ(204, s.call("POST", string("filelists/listeners/") + name)["code"]);
	}

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	client->emulateCommand("$MyINFO $ALL alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$1234567$");
	client->emulateCommand("$MyINFO $ALL bob some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$7654321$");
	client->fire(ClientListener::Connected(), client);
	auto alice = ClientManager::getInstance()->findLegacyUser("alice");
	auto bob = ClientManager::getInstance()->findLegacyUser("bob");
	ASSERT_TRUE(alice.user);
	ASSERT_TRUE(bob.user);
	const json aliceJson = { { "cid", alice.user->getCID().toBase32() }, { "hub_url", "dchub://127.0.0.1:1" } };
	const json bobJson = { { "cid", bob.user->getCID().toBase32() }, { "hub_url", "dchub://127.0.0.1:1" } };
	const string id = alice.user->getCID().toBase32();
	const string path = "filelists/" + id;

	EXPECT_TRUE(s.call("GET", "filelists")["data"].empty());
	EXPECT_EQ(422, s.call("POST", "filelists", { { "user", aliceJson }, { "directory", "Music" } })["code"]);
	EXPECT_EQ(422, s.call("POST", "filelists", json::object())["code"]);
	EXPECT_EQ(404, s.call("GET", path)["code"]);

	auto opened = s.call("POST", "filelists", { { "user", aliceJson }, { "directory", "/Music/" } });
	ASSERT_EQ(200, opened["code"]) << opened.dump();
	EXPECT_EQ(id, opened["data"]["id"]);
	EXPECT_EQ("download_pending", opened["data"]["state"]["id"]);
	EXPECT_TRUE(opened["data"]["location"].is_null());
	EXPECT_FALSE(opened["data"]["partial_list"].get<bool>());
	EXPECT_EQ(id, s.event("filelist_created")["data"]["id"]);
	EXPECT_EQ(409, s.call("POST", "filelists", { { "user", aliceJson } })["code"]);
	EXPECT_EQ(503, s.call("GET", path + "/items/0/10")["code"]);

	// The list arrives: write the file the queue would have downloaded
	const string tthA = testTTH('A'), tthB = testTTH('B'), tthC = testTTH('C');
	QueueManager::getInstance()->lockedOperation([&](const QueueItem::StringMap& queue) {
		for(const auto& i: queue) {
			if(i.second->isSet(QueueItem::FLAG_USER_LIST)) {
				const auto file = i.second->getListName();
				File::ensureDirectory(file);
				std::ofstream out(std::filesystem::u8path(file), std::ios::binary);
				out << "<?xml version=\"1.0\" encoding=\"utf-8\" standalone=\"yes\"?>\n"
					"<FileListing Version=\"1\" CID=\"" << id << "\" Base=\"/\" Generator=\"test\">\n"
					"<Directory Name=\"Music\"><File Name=\"a.mp3\" Size=\"10\" TTH=\"" << tthA << "\"/>"
					"<Directory Name=\"Rock\"><File Name=\"b.mp3\" Size=\"20\" TTH=\"" << tthB << "\"/></Directory></Directory>\n"
					"<File Name=\"readme.txt\" Size=\"5\" TTH=\"" << tthC << "\"/>\n</FileListing>\n";
				out.close();
				QueueManager::getInstance()->fire(QueueManagerListener::Finished(), i.second, Util::getFilePath(file), 0);
			}
		}
	});
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["state"]["id"] == "loaded"; }, 10000));
	auto loaded = s.call("GET", path);
	ASSERT_EQ(200, loaded["code"]);
	EXPECT_EQ(3, loaded["data"]["total_files"]);
	EXPECT_EQ(35, loaded["data"]["total_size"]);
	ASSERT_FALSE(loaded["data"]["location"].is_null());
	EXPECT_EQ("/Music/", loaded["data"]["location"]["path"]);
	EXPECT_EQ(30, loaded["data"]["location"]["size"]);
	auto updatedEvent = s.event("filelist_updated");
	ASSERT_FALSE(updatedEvent.is_null());
	EXPECT_EQ(id, updatedEvent["id"]);

	// The folder asked for is shown first: Rock, then a.mp3
	auto items = s.call("GET", path + "/items/0/10");
	ASSERT_EQ(200, items["code"]) << items.dump();
	EXPECT_EQ("/Music/", items["data"]["list_path"]);
	ASSERT_EQ(2u, items["data"]["items"].size());
	EXPECT_EQ("Rock", items["data"]["items"][0]["name"]);
	EXPECT_EQ("directory", items["data"]["items"][0]["type"]["id"]);
	EXPECT_EQ("/Music/Rock/", items["data"]["items"][0]["path"]);
	EXPECT_EQ(20, items["data"]["items"][0]["size"]);
	EXPECT_EQ("a.mp3", items["data"]["items"][1]["name"]);
	EXPECT_EQ(tthA, items["data"]["items"][1]["tth"]);
	EXPECT_EQ(10, items["data"]["items"][1]["size"]);
	const unsigned itemId = items["data"]["items"][1]["id"];
	auto oneItem = s.call("GET", path + "/items/" + std::to_string(itemId));
	ASSERT_EQ(200, oneItem["code"]);
	EXPECT_EQ("a.mp3", oneItem["data"]["name"]);
	EXPECT_EQ(404, s.call("GET", path + "/items/1")["code"]);

	// Another folder
	EXPECT_EQ(204, s.call("POST", path + "/directory", { { "list_path", "/" } })["code"]);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["location"]["path"] == "/"; }));
	items = s.call("GET", path + "/items/0/10");
	ASSERT_EQ(2u, items["data"]["items"].size());
	EXPECT_EQ("Music", items["data"]["items"][0]["name"]);
	EXPECT_EQ(404, s.call("POST", path + "/directory", { { "list_path", "/Nothing/" } })["code"]);
	EXPECT_EQ(422, s.call("POST", path + "/directory", { { "list_path", "Music" } })["code"]);

	EXPECT_FALSE(s.call("GET", path)["data"]["read"].get<bool>());
	EXPECT_EQ(204, s.call("POST", path + "/read")["code"]);
	EXPECT_TRUE(s.call("GET", path)["data"]["read"].get<bool>());
	EXPECT_EQ(1u, s.call("GET", "filelists")["data"].size());

	// A folder of the open list is queued at once
	const auto downloadDir = base / "list-downloads";
	std::filesystem::create_directories(downloadDir);
	auto download = s.call("POST", "filelists/directory_downloads", { { "user", aliceJson }, { "list_path", "/Music/" }, { "target_directory", downloadDir.u8string() } });
	ASSERT_EQ(200, download["code"]) << download.dump();
	EXPECT_EQ("queued", download["data"]["state"]);
	EXPECT_EQ("/Music/", download["data"]["list_path"]);
	EXPECT_EQ("Music", download["data"]["target_name"]);
	EXPECT_FALSE(s.event("filelist_directory_download_added").is_null());
	EXPECT_FALSE(s.event("filelist_directory_download_processed").is_null());
	EXPECT_FALSE(s.event("filelist_directory_download_removed").is_null());
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "queue/files/" + tthA)["data"].size() == 1 && s.call("GET", "queue/files/" + tthB)["data"].size() == 1; }));
	EXPECT_TRUE(s.call("GET", "filelists/directory_downloads")["data"].empty());
	EXPECT_EQ(422, s.call("POST", "filelists/directory_downloads", { { "user", aliceJson }, { "list_path", "Music" } })["code"]);

	// A folder of a user whose list is not open waits for the client to fetch the list
	auto waiting = s.call("POST", "filelists/directory_downloads", { { "user", bobJson }, { "list_path", "/Videos/" }, { "target_directory", downloadDir.u8string() }, { "priority", 5 } });
	ASSERT_EQ(200, waiting["code"]) << waiting.dump();
	EXPECT_EQ("pending", waiting["data"]["state"]);
	EXPECT_EQ(5, waiting["data"]["priority"]["id"]);
	const int downloadId = waiting["data"]["id"];
	EXPECT_EQ(400, s.call("POST", "filelists/directory_downloads", { { "user", bobJson }, { "list_path", "/Videos/" }, { "target_directory", downloadDir.u8string() } })["code"]);
	EXPECT_EQ(1u, s.call("GET", "filelists/directory_downloads")["data"].size());
	EXPECT_EQ(200, s.call("GET", "filelists/directory_downloads/" + std::to_string(downloadId))["code"]);
	EXPECT_EQ(204, s.call("DELETE", "filelists/directory_downloads/" + std::to_string(downloadId))["code"]);
	EXPECT_EQ(404, s.call("GET", "filelists/directory_downloads/" + std::to_string(downloadId))["code"]);
	EXPECT_EQ(404, s.call("DELETE", "filelists/directory_downloads/" + std::to_string(downloadId))["code"]);

	// Matching the queue against a user's list
	EXPECT_EQ(204, s.call("POST", "filelists/match_queue", { { "user", bobJson } })["code"]);

	// Permissions
	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto viewer = token("viewer", "viewer-password");
	EXPECT_EQ(200, http(h, "GET", "/api/v1/filelists", "", bearer(viewer)).status);
	EXPECT_EQ(200, http(h, "GET", "/api/v1/" + path, "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "POST", "/api/v1/filelists", json({ { "user", aliceJson } }).dump(), bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "DELETE", "/api/v1/" + path, "", bearer(viewer)).status);
	EXPECT_EQ(403, http(h, "GET", "/api/v1/filelists/directory_downloads", "", bearer(viewer)).status);

	// Closing
	EXPECT_EQ(204, s.call("DELETE", path)["code"]);
	EXPECT_EQ(id, s.event("filelist_removed")["data"]["id"]);
	EXPECT_EQ(404, s.call("GET", path)["code"]);
	EXPECT_EQ(404, s.call("DELETE", path)["code"]);

	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, partial_file_lists_are_asked_for_one_folder_at_a_time) {
	ConnectionManager::newInstance();
	DownloadManager::newInstance();
	std::shared_ptr<void> connections(nullptr, [](void*) {
		WebServerManager::getInstance()->stop();
		DownloadManager::deleteInstance();
		ConnectionManager::deleteInstance();
	});
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	client->fire(ClientListener::Connected(), client);

	// A user of an ADC hub: a user who is not of an NMDC hub
	auto adc = ClientManager::getInstance()->getUser(CID::generate());
	adc->setFlag(User::ONLINE);
	const string id = adc->getCID().toBase32();
	const string path = "filelists/" + id;
	const json adcJson = { { "cid", id }, { "hub_url", "dchub://127.0.0.1:1" } };
	ASSERT_TRUE(ClientManager::getInstance()->findUser(adc->getCID()));
	const HintedUser hinted(adc, "dchub://127.0.0.1:1");

	// The requests the client has queued: the folders of the lists asked for, in the form of the queue
	auto requests = [&] {
		std::vector<string> found;
		QueueManager::getInstance()->lockedOperation([&](const QueueItem::StringMap& queue) {
			for(const auto& i: queue) {
				if(i.second->isSet(QueueItem::FLAG_USER_LIST) && i.second->isSet(QueueItem::FLAG_PARTIAL_LIST)) {
					EXPECT_TRUE(i.second->isSet(QueueItem::FLAG_BACKGROUND_LIST));
					EXPECT_FALSE(i.second->isSet(QueueItem::FLAG_CLIENT_VIEW));
					found.push_back(Util::toAdcFile(i.second->getTempTarget()));
				}
			}
		});
		std::sort(found.begin(), found.end());
		return found;
	};
	auto targetOf = [&](const string& base) {
		string target;
		QueueManager::getInstance()->lockedOperation([&](const QueueItem::StringMap& queue) {
			for(const auto& i: queue) {
				if(i.second->isSet(QueueItem::FLAG_PARTIAL_LIST) && Util::toAdcFile(i.second->getTempTarget()) == base) {
					target = i.second->getTarget();
				}
			}
		});
		return target;
	};

	// The user answers a request: what the queue does when the partial list has come
	auto answer = [&](const string& base, const string& body) {
		const auto target = targetOf(base);
		EXPECT_FALSE(target.empty()) << base;
		const string xml = "<?xml version=\"1.0\" encoding=\"utf-8\" standalone=\"yes\"?>\n<FileListing Version=\"1\" CID=\"" + id +
			"\" Base=\"" + base + "\" Generator=\"test\">" + body + "</FileListing>";
		QueueManager::getInstance()->fire(QueueManagerListener::BackgroundPartialList(), hinted, xml, Util::toNmdcFile(base));
		QueueManager::getInstance()->remove(target);
	};

	const string tthA = testTTH('A'), tthB = testTTH('B');

	// Opening asks for the folder only
	auto opened = s.call("POST", "filelists", { { "user", adcJson }, { "directory", "/Music/" } });
	ASSERT_EQ(200, opened["code"]) << opened.dump();
	EXPECT_TRUE(opened["data"]["partial_list"].get<bool>());
	EXPECT_EQ("download_pending", opened["data"]["state"]["id"]);
	EXPECT_TRUE(opened["data"]["location"].is_null());
	EXPECT_EQ((std::vector<string>{ "/Music/" }), requests());
	EXPECT_EQ(503, s.call("GET", path + "/items/0/10")["code"]);

	answer("/Music/", "<Directory Name=\"Rock\" Incomplete=\"1\" Size=\"20\" Files=\"1\" Directories=\"0\"/><File Name=\"a.mp3\" Size=\"10\" TTH=\"" + tthA + "\"/>");
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["state"]["id"] == "loaded"; }, 10000));
	EXPECT_TRUE(requests().empty());
	auto loaded = s.call("GET", path);
	EXPECT_EQ("/Music/", loaded["data"]["location"]["path"]);
	auto items = s.call("GET", path + "/items/0/10");
	ASSERT_EQ(200, items["code"]) << items.dump();
	ASSERT_EQ(2u, items["data"]["items"].size());
	EXPECT_EQ("Rock", items["data"]["items"][0]["name"]);
	EXPECT_EQ(20, items["data"]["items"][0]["size"]);
	EXPECT_FALSE(items["data"]["items"][0]["complete"].get<bool>());
	EXPECT_EQ("a.mp3", items["data"]["items"][1]["name"]);

	// A folder the list knows without its content is shown at once and asked for
	ASSERT_EQ(204, s.call("POST", path + "/directory", { { "list_path", "/Music/Rock/" } })["code"]);
	EXPECT_EQ("/Music/Rock/", s.call("GET", path)["data"]["location"]["path"]);
	EXPECT_EQ("loading", s.call("GET", path)["data"]["state"]["id"]);
	EXPECT_EQ((std::vector<string>{ "/Music/Rock/" }), requests());
	// Asking again does not queue it twice
	ASSERT_EQ(204, s.call("POST", path + "/directory", { { "list_path", "/Music/Rock/" } })["code"]);
	EXPECT_EQ(1u, requests().size());
	answer("/Music/Rock/", "<File Name=\"b.mp3\" Size=\"30\" TTH=\"" + tthB + "\"/>");
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["state"]["id"] == "loaded"; }, 10000));
	items = s.call("GET", path + "/items/0/10");
	ASSERT_EQ(200, items["code"]) << items.dump();
	EXPECT_EQ("/Music/Rock/", items["data"]["list_path"]);
	ASSERT_EQ(1u, items["data"]["items"].size());
	EXPECT_EQ("b.mp3", items["data"]["items"][0]["name"]);

	// A folder that is read is not asked for again, unless the client asks for it to be reloaded
	ASSERT_EQ(204, s.call("POST", path + "/directory", { { "list_path", "/Music/Rock/" } })["code"]);
	EXPECT_TRUE(requests().empty());
	ASSERT_EQ(204, s.call("POST", path + "/directory", { { "list_path", "/Music/Rock/" }, { "reload", true } })["code"]);
	EXPECT_EQ((std::vector<string>{ "/Music/Rock/" }), requests());
	answer("/Music/Rock/", "<File Name=\"b.mp3\" Size=\"30\" TTH=\"" + tthB + "\"/><File Name=\"c.mp3\" Size=\"40\" TTH=\"" + tthA + "\"/>");
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path + "/items/0/10")["data"]["items"].size() == 2; }, 10000));

	// A folder the list does not know is shown when it has come
	ASSERT_EQ(204, s.call("POST", path + "/directory", { { "list_path", "/Other/" } })["code"]);
	EXPECT_EQ("/Music/Rock/", s.call("GET", path)["data"]["location"]["path"]);
	EXPECT_EQ((std::vector<string>{ "/Other/" }), requests());
	answer("/Other/", "<File Name=\"o.txt\" Size=\"1\" TTH=\"" + tthA + "\"/>");
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["location"]["path"] == "/Other/"; }, 10000));
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["state"]["id"] == "loaded"; }, 10000));

	// A folder the user will not send: the list stays as it was
	ASSERT_EQ(204, s.call("POST", path + "/directory", { { "list_path", "/Gone/" } })["code"]);
	EXPECT_EQ("loading", s.call("GET", path)["data"]["state"]["id"]);
	const auto gone = targetOf("/Gone/");
	ASSERT_FALSE(gone.empty());
	QueueManager::getInstance()->remove(gone);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["state"]["id"] == "loaded"; }, 10000));
	EXPECT_EQ("/Other/", s.call("GET", path)["data"]["location"]["path"]);

	// A user who is offline is not asked for more
	adc->unsetFlag(User::ONLINE);
	EXPECT_EQ(400, s.call("POST", path + "/directory", { { "list_path", "/Music/" }, { "reload", true } })["code"]);
	EXPECT_TRUE(requests().empty());
	adc->setFlag(User::ONLINE);

	// Closing takes back the folders that are still asked for
	ASSERT_EQ(204, s.call("POST", path + "/directory", { { "list_path", "/Later/" } })["code"]);
	EXPECT_EQ(1u, requests().size());
	EXPECT_EQ(204, s.call("DELETE", path)["code"]);
	EXPECT_TRUE(requests().empty());
	EXPECT_EQ(404, s.call("GET", path)["code"]);

	// A list whose first folder does not come has failed
	opened = s.call("POST", "filelists", { { "user", adcJson }, { "directory", "/" } });
	ASSERT_EQ(200, opened["code"]) << opened.dump();
	EXPECT_EQ((std::vector<string>{ "/" }), requests());
	const auto first = targetOf("/");
	ASSERT_FALSE(first.empty());
	QueueManager::getInstance()->remove(first);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["state"]["id"] == "download_failed"; }, 10000));

	// What can't be read fails the list too
	EXPECT_EQ(204, s.call("DELETE", path)["code"]);
	opened = s.call("POST", "filelists", { { "user", adcJson }, { "directory", "/" } });
	ASSERT_EQ(200, opened["code"]) << opened.dump();
	QueueManager::getInstance()->fire(QueueManagerListener::BackgroundPartialList(), hinted, "this is not a list", string());
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["state"]["id"] == "download_failed"; }, 10000));
	EXPECT_EQ(204, s.call("DELETE", path)["code"]);

	// The hooks of a client decide what a folder shows: a file that is rejected is left out, and each is asked once.
	WsClient h;
	ASSERT_TRUE(h.open(port));
	ASSERT_EQ(200, h.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	const string hook = "filelist_load_file_hook";
	ASSERT_EQ(204, h.call("POST", "filelists/hooks/" + hook, { { "id", "test" }, { "name", "Test hook" } })["code"]);
	opened = s.call("POST", "filelists", { { "user", adcJson }, { "directory", "/Hooked/" } });
	ASSERT_EQ(200, opened["code"]) << opened.dump();
	answer("/Hooked/", "<Directory Name=\"Sub\" Incomplete=\"1\" Size=\"20\" Files=\"1\" Directories=\"0\"/><File Name=\"a.mp3\" Size=\"10\" TTH=\"" + tthA +
		"\"/><File Name=\"b.mp3\" Size=\"10\" TTH=\"" + tthB + "\"/>");
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", path)["data"]["state"]["id"] == "loaded"; }, 10000));

	const int itemsCall = s.send("GET", path + "/items/0/10");
	std::set<string> asked;
	for(int i = 0; i < 2; ++i) {
		auto ask = h.event(hook);
		ASSERT_FALSE(ask.is_null());
		const string name = ask["data"]["file"]["name"];
		asked.insert(name);
		EXPECT_EQ(id, ask["data"]["filelist_id"]);
		const string how = name == "b.mp3" ? "reject" : "resolve";
		const json body = name == "b.mp3" ? json({ { "reject_id", "no" }, { "message", "Not wanted" } }) : json::object();
		EXPECT_EQ(204, h.call("POST", "filelists/hooks/" + hook + "/" + std::to_string(ask["completion_id"].get<int>()) + "/" + how, body)["code"]);
	}
	EXPECT_EQ((std::set<string>{ "a.mp3", "b.mp3" }), asked);
	items = s.wait(itemsCall);
	ASSERT_EQ(200, items["code"]) << items.dump();
	ASSERT_EQ(2u, items["data"]["items"].size());
	EXPECT_EQ("Sub", items["data"]["items"][0]["name"]);
	EXPECT_EQ("a.mp3", items["data"]["items"][1]["name"]);
	items = s.call("GET", path + "/items/0/10");
	EXPECT_EQ(2u, items["data"]["items"].size());
	EXPECT_TRUE(h.event(hook, 300).is_null());

	ASSERT_EQ(204, h.call("DELETE", "filelists/hooks/" + hook)["code"]);
	EXPECT_EQ(3u, s.call("GET", path + "/items/0/10")["data"]["items"].size());
	EXPECT_EQ(204, s.call("DELETE", path)["code"]);

	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, incoming_messages_and_results_wait_for_the_clients_that_take_part_in_hooks) {
	ConnectionManager::newInstance();
	DownloadManager::newInstance();
	std::shared_ptr<void> connections(nullptr, [](void*) {
		WebServerManager::getInstance()->stop();
		DownloadManager::deleteInstance();
		ConnectionManager::deleteInstance();
	});
	startServer();
	WsClient s, c;
	ASSERT_TRUE(s.open(port));
	ASSERT_TRUE(c.open(port));
	for(auto* w: { &s, &c }) {
		ASSERT_EQ(200, w->call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	}
	ASSERT_EQ(204, c.call("POST", "hubs/listeners/hub_message")["code"]);
	ASSERT_EQ(204, c.call("POST", "private_chat/listeners/private_chat_message")["code"]);

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	client->emulateCommand("$MyINFO $ALL alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)\x01$$1234567$");
	client->fire(ClientListener::Connected(), client);
	auto alice = ClientManager::getInstance()->findLegacyUser("alice");
	ASSERT_TRUE(alice.user);
	ASSERT_TRUE(waitUntil([&] { return c.call("GET", "hubs")["data"].size() == 1; }));
	const string hubPath = "hubs/" + std::to_string(client->getUniqueId());

	// The words of the chat messages the hub shows
	auto shown = [&] {
		std::vector<string> found;
		const auto listed = c.call("GET", hubPath + "/messages/50");
		for(const auto& m: listed["data"]) {
			if(m.contains("chat_message")) {
				found.push_back(m["chat_message"]["text"]);
			}
		}
		return found;
	};
	auto answer = [&](const string& module, const string& hook, const json& ask, const string& how, const json& body = json::object()) {
		return s.call("POST", module + "/hooks/" + hook + "/" + std::to_string(ask["completion_id"].get<int>()) + "/" + how, body)["code"].get<int>();
	};

	// With no one in the hook the message is shown at once.
	client->emulateCommand("<alice> first");
	auto msg = c.event("hub_message");
	ASSERT_FALSE(msg.is_null());
	EXPECT_EQ("first", msg["data"]["text"]);

	const string hook = "hub_incoming_message_hook";
	ASSERT_EQ(204, s.call("POST", "hubs/hooks/" + hook, { { "id", "test" }, { "name", "Test hook" } })["code"]);

	// The message waits for the answer, and the one after it for that. A highlight that is sent is added.
	client->emulateCommand("<alice> second http://example.com/ bye");
	client->emulateCommand("<alice> third");
	auto ask = s.event(hook);
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ("second http://example.com/ bye", ask["data"]["text"]);
	EXPECT_EQ("alice", ask["data"]["from"]["nick"]);
	EXPECT_EQ(std::vector<string>{ "first" }, shown());
	EXPECT_TRUE(s.event(hook, 300).is_null());
	EXPECT_EQ(204, answer("hubs", hook, ask, "resolve", { { "highlights", json::array({
		{ { "type", "bold" }, { "start", 0 }, { "end", 6 } },
		{ { "type", "bold" }, { "start", 3 }, { "end", 99 } },
		{ { "type", "no_such_type" }, { "start", 0 }, { "end", 2 } } }) } }));
	msg = c.event("hub_message");
	ASSERT_FALSE(msg.is_null());
	EXPECT_EQ("second http://example.com/ bye", msg["data"]["text"]);
	ASSERT_EQ(2u, msg["data"]["highlights"].size());
	EXPECT_EQ("bold", msg["data"]["highlights"][0]["type"]);
	EXPECT_EQ("second", msg["data"]["highlights"][0]["text"]);
	EXPECT_EQ("test", msg["data"]["highlights"][0]["tag"]);
	EXPECT_EQ("link_url", msg["data"]["highlights"][1]["type"]);

	// Rejecting drops the message (for the web view)
	ask = s.event(hook);
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ("third", ask["data"]["text"]);
	EXPECT_EQ(204, answer("hubs", hook, ask, "reject", { { "reject_id", "no" }, { "message", "Not wanted" } }));
	client->emulateCommand("<alice> fourth");
	ask = s.event(hook);
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ(204, answer("hubs", hook, ask, "resolve"));
	msg = c.event("hub_message");
	ASSERT_FALSE(msg.is_null());
	EXPECT_EQ("fourth", msg["data"]["text"]);
	EXPECT_EQ((std::vector<string>{ "first", "second http://example.com/ bye", "fourth" }), shown());

	// A subscriber that leaves while it is asked doesn't hold the message back.
	client->emulateCommand("<alice> fifth");
	ask = s.event(hook);
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ(204, s.call("DELETE", "hubs/hooks/" + hook)["code"]);
	msg = c.event("hub_message");
	ASSERT_FALSE(msg.is_null());
	EXPECT_EQ("fifth", msg["data"]["text"]);

	// Private chats: the chat is opened when the message was let through.
	const string privateHook = "private_chat_incoming_message_hook";
	ASSERT_EQ(204, s.call("POST", "private_chat/hooks/" + privateHook, { { "id", "test" }, { "name", "Test hook" } })["code"]);
	client->emulateCommand("$To: me From: alice $<alice> psst");
	ask = s.event(privateHook);
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ("psst", ask["data"]["text"]);
	EXPECT_EQ("alice", ask["data"]["reply_to"]["nick"]);
	EXPECT_TRUE(s.call("GET", "private_chat")["data"].empty());
	EXPECT_EQ(204, answer("private_chat", privateHook, ask, "reject", { { "reject_id", "no" }, { "message", "Not wanted" } }));
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", "private_chat")["data"].empty(); }));
	client->emulateCommand("$To: me From: alice $<alice> psst again");
	ask = s.event(privateHook);
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ(204, answer("private_chat", privateHook, ask, "resolve"));
	msg = c.event("private_chat_message");
	ASSERT_FALSE(msg.is_null());
	EXPECT_EQ("psst again", msg["data"]["text"]);
	EXPECT_EQ(1u, s.call("GET", "private_chat")["data"].size());
	EXPECT_EQ(204, s.call("DELETE", "private_chat/hooks/" + privateHook)["code"]);

	// Search results of a search of the web interface
	auto created = s.call("POST", "search", { { "expiration", 0 } });
	ASSERT_EQ(200, created["code"]) << created.dump();
	const string searchPath = "search/" + std::to_string(created["data"]["id"].get<int>());
	auto sent = s.call("POST", searchPath + "/hub_search", { { "query", { { "pattern", "linux iso" } } } });
	ASSERT_EQ(200, sent["code"]) << sent.dump();
	const string searchId = sent["data"]["search_id"];
	const string resultHook = "search_incoming_user_result_hook";
	ASSERT_EQ(204, s.call("POST", "search/hooks/" + resultHook, { { "id", "test" }, { "name", "Test hook" } })["code"]);

	auto result = [&](const string& file, const string& token) {
		SearchResultPtr sr(new SearchResult(HintedUser(alice.user, "dchub://127.0.0.1:1"), SearchResult::TYPE_FILE, 3, 2, 1000, file, "hub",
			"192.0.2.5", TTHValue(testTTH(file.back())), token, Style()));
		SearchManager::getInstance()->fire(SearchManagerListener::SR(), sr);
	};

	result("Share\\linux iso A", searchId);
	result("Share\\linux iso B", searchId);
	// A result of someone else's search is not asked about
	result("Share\\linux iso C", "another search");
	ask = s.event(resultHook);
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ("linux iso A", ask["data"]["name"]);
	EXPECT_EQ("alice", ask["data"]["user"]["nicks"]);
	EXPECT_EQ(204, answer("search", resultHook, ask, "resolve"));
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", searchPath)["data"]["result_count"] == 1; }));

	ask = s.event(resultHook);
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ("linux iso B", ask["data"]["name"]);
	EXPECT_EQ(204, answer("search", resultHook, ask, "reject", { { "reject_id", "no" }, { "message", "Not wanted" } }));
	EXPECT_TRUE(s.event(resultHook, 300).is_null());
	EXPECT_EQ(1, s.call("GET", searchPath)["data"]["result_count"]);

	ASSERT_EQ(204, s.call("DELETE", "search/hooks/" + resultHook)["code"]);
	result("Share\\linux iso D", searchId);
	EXPECT_TRUE(waitUntil([&] { return s.call("GET", searchPath)["data"]["result_count"] == 2; }));

	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, files_a_client_uploads_are_shared_for_a_hub_or_a_user) {
	addUser("viewer", "viewer-password", { "share_view" });
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	for(auto name: { "share_temp_item_added", "share_temp_item_removed" }) {
		ASSERT_EQ(204, s.call("POST", string("share/listeners/") + name)["code"]);
	}

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	client->emulateCommand("$MyINFO $ALL alice some description<DCPP V:1.0,M:A,H:1/0/0,S:3>$ $LAN(T3)$$1234567$");
	client->fire(ClientListener::Connected(), client);
	auto alice = ClientManager::getInstance()->findLegacyUser("alice");
	ASSERT_TRUE(alice.user);
	const string cid = alice.user->getCID().toBase32();

	WebClient h;
	ASSERT_TRUE(h.open(port, false));
	const auto admin = token("admin", "secret-password");
	const string content = "hello temp share";

	// Only a client that is logged in, and may use the file system, can upload.
	EXPECT_EQ(401, http(h, "POST", "/temp", content).status);
	EXPECT_EQ(401, http(h, "POST", "/temp", content, bearer(token("viewer", "viewer-password"))).status);
	EXPECT_EQ(405, http(h, "GET", "/temp", "", bearer(admin)).status);
	EXPECT_EQ(400, http(h, "POST", "/temp", "", bearer(admin)).status);

	// The name is the name of a file, whatever the client sent
	auto up = http(h, "POST", "/temp", content, bearer(admin) + "X-File-Name: ../sub/notes.txt\r\n");
	ASSERT_EQ(201, up.status) << up.head;
	const auto at = up.head.find("Location: ");
	ASSERT_NE(string::npos, at);
	const string fileId = up.head.substr(at + 10, up.head.find("\r\n", at) - at - 10);
	EXPECT_FALSE(fileId.empty());

	// What a share needs is checked first
	const json hub = { { "hub_url", "dchub://127.0.0.1:1" } };
	EXPECT_EQ(422, s.call("POST", "share/temp_shares", { { "file_id", fileId }, { "name", "notes.txt" } })["code"]) << "no hub";
	EXPECT_EQ(422, s.call("POST", "share/temp_shares", { { "file_id", "nonsense" }, { "name", "notes.txt" }, { "hub_url", "dchub://127.0.0.1:1" } })["code"]);
	EXPECT_EQ(422, s.call("POST", "share/temp_shares", { { "name", "notes.txt" }, { "hub_url", "dchub://127.0.0.1:1" } })["code"]);
	EXPECT_EQ(422, s.call("POST", "share/temp_shares", { { "file_id", fileId }, { "name", "notes.txt" }, { "hub_url", "dchub://127.0.0.1:1" }, { "cid", "bad" } })["code"]);

	// Shared with a user of the hub
	auto shared = s.call("POST", "share/temp_shares", { { "file_id", fileId }, { "name", "notes.txt" }, { "cid", cid }, { "hub_url", "dchub://127.0.0.1:1" } });
	ASSERT_EQ(200, shared["code"]) << shared.dump();
	const string magnet = shared["data"]["magnet"];
	EXPECT_NE(string::npos, magnet.find("urn:tree:tiger:")) << magnet;
	EXPECT_NE(string::npos, magnet.find("notes.txt")) << magnet;
	ASSERT_TRUE(shared["data"]["item"].is_object());
	EXPECT_EQ("notes.txt", shared["data"]["item"]["name"]);
	EXPECT_EQ(static_cast<int>(content.size()), shared["data"]["item"]["size"]);
	const uint32_t itemId = shared["data"]["item"]["id"];

	auto added = s.event("share_temp_item_added");
	ASSERT_FALSE(added.is_null());
	EXPECT_EQ(itemId, added["data"]["id"]);
	auto listed = s.call("GET", "share/temp_shares");
	ASSERT_EQ(1u, listed["data"].size());
	EXPECT_EQ(itemId, listed["data"][0]["id"]);

	// The same file again is the same share; the user object works as well
	auto again = s.call("POST", "share/temp_shares", { { "file_id", fileId }, { "name", "notes.txt" }, { "user", { { "cid", cid }, { "hub_url", "dchub://127.0.0.1:1" } } } });
	ASSERT_EQ(200, again["code"]) << again.dump();
	EXPECT_EQ(itemId, again["data"]["item"]["id"]);
	EXPECT_EQ(1u, s.call("GET", "share/temp_shares")["data"].size());

	// For the user's only hub it needs no address
	EXPECT_EQ(200, s.call("POST", "share/temp_shares", { { "file_id", fileId }, { "name", "other.txt" }, { "cid", cid } })["code"]);

	EXPECT_EQ(204, s.call("DELETE", "share/temp_shares/" + std::to_string(itemId))["code"]);
	auto removed = s.event("share_temp_item_removed");
	ASSERT_FALSE(removed.is_null());
	EXPECT_EQ(itemId, removed["data"]["id"]);
	EXPECT_TRUE(s.call("GET", "share/temp_shares")["data"].empty());

	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, searches_of_other_users_are_events_for_a_client_that_listens) {
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	client->fire(ClientListener::Connected(), client);
	ASSERT_TRUE(waitUntil([&] { return s.call("GET", "hubs")["data"].size() == 1; }));

	// What the hub tells the client when a user searches (the hub window's state does not matter here)
	auto search = [&](const string& terms, int sizeMode, int64_t size) {
		client->fire(ClientListener::NmdcSearch(), client, string("192.0.2.5:412"), sizeMode, size, static_cast<int>(SearchManager::TYPE_ANY), terms);
	};

	// Nothing is sent to a client that doesn't listen
	search("nobody$cares", SearchManager::SIZE_DONTCARE, 0);
	EXPECT_TRUE(s.event("search_incoming_search", 300).is_null());

	ASSERT_EQ(204, s.call("POST", "search/listeners/search_incoming_search")["code"]);
	search("linux$iso", SearchManager::SIZE_DONTCARE, 0);
	auto e = s.event("search_incoming_search");
	ASSERT_FALSE(e.is_null());
	EXPECT_EQ("linux iso", e["data"]["query"]["pattern"]);
	EXPECT_EQ("any", e["data"]["query"]["file_type"]);
	EXPECT_TRUE(e["data"]["query"]["min_size"].is_null());
	EXPECT_TRUE(e["data"]["results"].is_array());
	EXPECT_EQ("dchub://127.0.0.1:1", e["data"]["hub"]["hub_url"]);

	// A size limit
	search("big", SearchManager::SIZE_ATMOST, 5000);
	e = s.event("search_incoming_search");
	ASSERT_FALSE(e.is_null());
	EXPECT_EQ("big", e["data"]["query"]["pattern"]);
	EXPECT_EQ(5000, e["data"]["query"]["max_size"]);
	EXPECT_TRUE(e["data"]["query"]["min_size"].is_null());

	ASSERT_EQ(204, s.call("DELETE", "search/listeners/search_incoming_search")["code"]);
	search("again", SearchManager::SIZE_DONTCARE, 0);
	EXPECT_TRUE(s.event("search_incoming_search", 300).is_null());

	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, hooks_let_a_subscriber_stop_or_change_what_a_client_does) {
	startServer();
	WsClient s, c;
	ASSERT_TRUE(s.open(port));
	ASSERT_TRUE(c.open(port));
	for(auto* w: { &s, &c }) {
		ASSERT_EQ(200, w->call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	}

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	const string path = "hubs/" + std::to_string(client->getUniqueId());
	ASSERT_TRUE(waitUntil([&] { return c.call("GET", path)["code"] == 200; }));

	// Subscribing
	const string hook = "hooks/hub_outgoing_message_hook";
	EXPECT_EQ(404, s.call("GET", "hubs/hooks/no_such_hook")["code"]);
	EXPECT_EQ(422, s.call("POST", "hubs/" + hook, { { "id", "x" } })["code"]);
	ASSERT_EQ(204, s.call("POST", "hubs/" + hook, { { "id", "test", }, { "name", "Test hook" } })["code"]);
	EXPECT_EQ(409, c.call("POST", "hubs/" + hook, { { "id", "test" }, { "name", "Copy" } })["code"]);
	auto listed = c.call("GET", "hubs/" + hook);
	ASSERT_EQ(200, listed["code"]);
	ASSERT_EQ(1u, listed["data"].size());
	EXPECT_EQ("Test hook", listed["data"][0]["name"]);

	// Resolving lets the message go on (it then fails, as the hub isn't connected).
	int call = c.send("POST", path + "/chat_message", { { "text", "hello" }, { "third_person", true } });
	auto ask = s.event("hub_outgoing_message_hook");
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ("hello", ask["data"]["text"]);
	EXPECT_TRUE(ask["data"]["third_person"].get<bool>());
	EXPECT_EQ("dchub://127.0.0.1:1", ask["data"]["hub_url"]);
	const string answerPath = "hubs/" + hook + "/" + std::to_string(ask["completion_id"].get<int>());
	EXPECT_EQ(204, s.call("POST", answerPath + "/resolve", json::object())["code"]);
	auto reply = c.wait(call);
	EXPECT_EQ(500, reply["code"]);
	// An answer is taken once.
	EXPECT_EQ(404, s.call("POST", answerPath + "/resolve", json::object())["code"]);
	EXPECT_EQ(404, s.call("POST", "hubs/hooks/hub_outgoing_message_hook/999999/resolve", json::object())["code"]);

	// Rejecting stops it, with the reason.
	call = c.send("POST", path + "/chat_message", { { "text", "buy now" } });
	ask = s.event("hub_outgoing_message_hook");
	ASSERT_FALSE(ask.is_null());
	const string rejectPath = "hubs/" + hook + "/" + std::to_string(ask["completion_id"].get<int>()) + "/reject";
	EXPECT_EQ(422, s.call("POST", rejectPath, json::object())["code"]);
	EXPECT_EQ(204, s.call("POST", rejectPath, { { "reject_id", "spam" }, { "message", "No spamming" } })["code"]);
	reply = c.wait(call);
	EXPECT_EQ(400, reply["code"]);
	EXPECT_EQ("No spamming", reply["error"]["message"]);

	// Another session can't answer for the subscriber.
	call = c.send("POST", path + "/chat_message", { { "text", "again" } });
	ask = s.event("hub_outgoing_message_hook");
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ(404, c.call("POST", "hubs/" + hook + "/" + std::to_string(ask["completion_id"].get<int>()) + "/resolve", json::object())["code"]);

	// A subscriber that leaves while it is asked doesn't hold the call up.
	EXPECT_EQ(204, s.call("DELETE", "hubs/" + hook)["code"]);
	EXPECT_EQ(500, c.wait(call)["code"]);
	EXPECT_EQ(404, s.call("DELETE", "hubs/" + hook)["code"]);
	EXPECT_TRUE(c.call("GET", "hubs/" + hook)["data"].empty());

	// Without subscribers nothing is asked.
	EXPECT_EQ(500, c.call("POST", path + "/chat_message", { { "text", "hello" } })["code"]);

	// A subscriber that doesn't answer in time is skipped (the timeout is two seconds).
	ASSERT_EQ(204, s.call("POST", "hubs/" + hook, { { "id", "slow" }, { "name", "Slow hook" } })["code"]);
	const auto started = std::chrono::steady_clock::now();
	call = c.send("POST", path + "/chat_message", { { "text", "waiting" } });
	ask = s.event("hub_outgoing_message_hook");
	ASSERT_FALSE(ask.is_null());
	reply = c.wait(call);
	EXPECT_EQ(500, reply["code"]);
	EXPECT_GE(std::chrono::steady_clock::now() - started, std::chrono::milliseconds(1500));
	EXPECT_EQ(404, s.call("POST", "hubs/" + hook + "/" + std::to_string(ask["completion_id"].get<int>()) + "/resolve", json::object())["code"]);
	EXPECT_EQ(204, s.call("DELETE", "hubs/" + hook)["code"]);

	// Hooks of the queue: the subscriber may move the download and change its priority.
	const auto dir = base / "hooked";
	const auto moved = base / "moved";
	std::filesystem::create_directories(dir);
	std::filesystem::create_directories(moved);
	ASSERT_EQ(204, s.call("POST", "queue/hooks/queue_add_bundle_hook", { { "id", "q" }, { "name", "Queue hook" } })["code"]);
	call = c.send("POST", "queue/bundles/file", { { "target_directory", dir.u8string() }, { "target_name", "a.bin" }, { "size", 1000 }, { "tth", testTTH('C') } });
	ask = s.event("queue_add_bundle_hook");
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ("a.bin", ask["data"]["bundle_data"]["name"]);
	EXPECT_EQ("file", ask["data"]["bundle_data"]["type"]["id"]);
	EXPECT_NE(string::npos, ask["data"]["target_directory"].get<string>().find("hooked"));
	EXPECT_EQ(204, s.call("POST", "queue/hooks/queue_add_bundle_hook/" + std::to_string(ask["completion_id"].get<int>()) + "/resolve",
		{ { "target_directory", moved.u8string() }, { "priority", 5 } })["code"]);
	reply = c.wait(call);
	ASSERT_EQ(200, reply["code"]) << reply.dump();
	auto files = c.call("GET", "queue/files/" + testTTH('C'));
	ASSERT_EQ(200, files["code"]);
	ASSERT_EQ(1u, files["data"].size());
	EXPECT_NE(string::npos, files["data"][0]["target"].get<string>().find("moved"));
	EXPECT_EQ(5, files["data"][0]["priority"]["id"]);

	// Rejecting a bundle keeps it out of the queue.
	call = c.send("POST", "queue/bundles/file", { { "target_directory", dir.u8string() }, { "target_name", "b.bin" }, { "size", 1000 }, { "tth", testTTH('D') } });
	ask = s.event("queue_add_bundle_hook");
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ(204, s.call("POST", "queue/hooks/queue_add_bundle_hook/" + std::to_string(ask["completion_id"].get<int>()) + "/reject",
		{ { "reject_id", "no" }, { "message", "Not that one" } })["code"]);
	EXPECT_EQ(400, c.wait(call)["code"]);
	EXPECT_TRUE(c.call("GET", "queue/files/" + testTTH('D'))["data"].empty());

	// Directory bundles ask about every file too.
	ASSERT_EQ(204, s.call("POST", "queue/hooks/queue_add_bundle_file_hook", { { "id", "f" }, { "name", "File hook" } })["code"]);
	call = c.send("POST", "queue/bundles/directory", { { "target_directory", dir.u8string() }, { "target_name", "dirbundle" },
		{ "files", { { { "name", "x/one.bin" }, { "size", 10 }, { "tth", testTTH('E') } } } } });
	ask = s.event("queue_add_bundle_hook");
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ("directory", ask["data"]["bundle_data"]["type"]["id"]);
	EXPECT_EQ(204, s.call("POST", "queue/hooks/queue_add_bundle_hook/" + std::to_string(ask["completion_id"].get<int>()) + "/resolve", json::object())["code"]);
	ask = s.event("queue_add_bundle_file_hook");
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ("x/one.bin", ask["data"]["file_data"]["name"]);
	EXPECT_EQ(testTTH('E'), ask["data"]["file_data"]["tth"]);
	EXPECT_EQ(204, s.call("POST", "queue/hooks/queue_add_bundle_file_hook/" + std::to_string(ask["completion_id"].get<int>()) + "/resolve", { { "priority", 2 } })["code"]);
	reply = c.wait(call);
	ASSERT_EQ(200, reply["code"]) << reply.dump();
	files = c.call("GET", "queue/files/" + testTTH('E'));
	ASSERT_EQ(1u, files["data"].size());
	EXPECT_EQ(2, files["data"][0]["priority"]["id"]);

	// Private chat messages have a hook of their own.
	ASSERT_EQ(204, s.call("POST", "private_chat/hooks/private_chat_outgoing_message_hook", { { "id", "p" }, { "name", "PM hook" } })["code"]);
	EXPECT_EQ(404, s.call("POST", "private_chat/hooks/hub_outgoing_message_hook", { { "id", "p" }, { "name", "PM hook" } })["code"]);

	// Menus: the client lists the items of a menu (asking the subscribers) and tells which one was chosen.
	ASSERT_EQ(204, s.call("POST", "menus/hooks/transfers_list_menuitems", { { "id", "ext-menu" }, { "name", "Menu extension" } })["code"]);
	ASSERT_EQ(204, s.call("POST", "menus/listeners/transfers_menuitem_selected")["code"]);
	call = c.send("POST", "menus/transfers/list_grouped", { { "supports", { "urls" } } });
	ask = s.event("transfers_list_menuitems");
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ("urls", ask["data"]["supports"][0]);
	EXPECT_TRUE(ask["data"]["permissions"].is_array());
	const string menuAnswer = "menus/hooks/transfers_list_menuitems/" + std::to_string(ask["completion_id"].get<int>()) + "/resolve";
	EXPECT_EQ(204, s.call("POST", menuAnswer, { { "menuitems", { { { "id", "open" }, { "title", "Open" }, { "children", { { { "id", "sub" }, { "title", "Sub" } } } } } } } })["code"]);
	reply = c.wait(call);
	ASSERT_EQ(200, reply["code"]) << reply.dump();
	ASSERT_EQ(1u, reply["data"].size());
	EXPECT_EQ("ext-menu", reply["data"][0]["id"]);
	EXPECT_EQ("Menu extension", reply["data"][0]["title"]);
	EXPECT_EQ("open", reply["data"][0]["items"][0]["id"]);
	EXPECT_EQ("ext-menu", reply["data"][0]["items"][0]["hook_id"]);
	EXPECT_EQ("sub", reply["data"][0]["items"][0]["children"][0]["id"]);

	// An answer that isn't a menu is left out.
	call = c.send("POST", "menus/transfers/list_grouped", json::object());
	ask = s.event("transfers_list_menuitems");
	ASSERT_FALSE(ask.is_null());
	EXPECT_EQ(204, s.call("POST", "menus/hooks/transfers_list_menuitems/" + std::to_string(ask["completion_id"].get<int>()) + "/resolve", { { "menuitems", { { { "title", "No id" } } } } })["code"]);
	reply = c.wait(call);
	ASSERT_EQ(200, reply["code"]);
	EXPECT_TRUE(reply["data"].empty());

	// Menus about items need the items.
	EXPECT_EQ(422, c.call("POST", "menus/queue_file/list_grouped", json::object())["code"]);
	EXPECT_EQ(422, c.call("POST", "menus/hub_user/list_grouped", { { "selected_ids", { 1 } } })["code"]);
	EXPECT_EQ(204, c.call("POST", "menus/queue_file/select", { { "hook_id", "ext-menu" }, { "menuitem_id", "open" }, { "selected_ids", { 1, 2 } } })["code"]);
	EXPECT_EQ(422, c.call("POST", "menus/transfers/select", { { "menuitem_id", "open" } })["code"]);

	// The extension hears which item was chosen.
	EXPECT_EQ(204, c.call("POST", "menus/transfers/select", { { "hook_id", "ext-menu" }, { "menuitem_id", "open" }, { "form_value", { { "k", "v" } } } })["code"]);
	auto chosen = s.event("transfers_menuitem_selected");
	ASSERT_FALSE(chosen.is_null());
	EXPECT_EQ("ext-menu", chosen["data"]["hook_id"]);
	EXPECT_EQ("open", chosen["data"]["menuitem_id"]);
	EXPECT_EQ("transfers", chosen["data"]["menu_id"]);
	EXPECT_EQ("v", chosen["data"]["form_values"]["k"]);

	// No extensions here.
	auto ext = c.call("GET", "extensions");
	ASSERT_EQ(200, ext["code"]);
	EXPECT_TRUE(ext["data"].empty());
	EXPECT_EQ(501, c.call("POST", "extensions", json::object())["code"]);
	EXPECT_EQ(404, c.call("GET", "extensions/airdcpp-nothing")["code"]);

	// A socket that goes takes its subscriptions along.
	s.c.sock.reset();
	EXPECT_TRUE(waitUntil([&] { return c.call("GET", "queue/hooks/queue_add_bundle_hook")["data"].empty(); }));

	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, stopping_the_server_does_not_wait_for_hooks) {
	startServer();
	WsClient s, c;
	ASSERT_TRUE(s.open(port));
	ASSERT_TRUE(c.open(port));
	for(auto* w: { &s, &c }) {
		ASSERT_EQ(200, w->call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);
	}

	auto* client = ClientManager::getInstance()->getClient("dchub://127.0.0.1:1");
	const string path = "hubs/" + std::to_string(client->getUniqueId());
	ASSERT_TRUE(waitUntil([&] { return c.call("GET", path)["code"] == 200; }));
	// A long timeout: stopping must end the wait, not sit it out.
	ASSERT_EQ(204, s.call("POST", "settings/set", { { "outgoing_chat_message_hook_timeout", 60 } })["code"]);
	ASSERT_EQ(204, s.call("POST", "hubs/hooks/hub_outgoing_message_hook", { { "id", "test" }, { "name", "Test hook" } })["code"]);

	c.send("POST", path + "/chat_message", { { "text", "hello" } });
	ASSERT_FALSE(s.event("hub_outgoing_message_hook").is_null());

	const auto started = std::chrono::steady_clock::now();
	WebServerManager::getInstance()->stop();
	EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(10));

	ClientManager::getInstance()->putClient(client);
}

TEST_F(webhubs, hook_and_menu_calls_survive_bad_input) {
	startServer();
	WsClient s;
	ASSERT_TRUE(s.open(port));
	ASSERT_EQ(200, s.call("POST", "sessions/authorize", { { "username", "admin" }, { "password", "secret-password" } })["code"]);

	const std::vector<json> bodies = {
		json(), json::object(), json::array(), json(1), json("text"), json(true), json(nullptr),
		{ { "id", 1 }, { "name", 2 } }, { { "id", json::array() }, { "name", json::object() } },
		{ { "id", string(100000, 'x') }, { "name", string(100000, 'y') } },
		{ { "selected_ids", "no" } }, { { "selected_ids", { json::object() } }, { "entity_id", json::array() } },
		{ { "hook_id", 5 }, { "menuitem_id", 6 } }, { { "supports", 3 } }, { { "form_value", 3 } },
		{ { "reject_id", 1 }, { "message", 2 } }, { { "menuitems", "x" } }, { { "menuitems", { 1, 2 } } },
		{ { "target_directory", 3 }, { "priority", "high" } },
	};

	const std::vector<std::pair<string, string>> targets = {
		{ "POST", "hubs/hooks/hub_outgoing_message_hook" }, { "DELETE", "hubs/hooks/hub_outgoing_message_hook" }, { "GET", "hubs/hooks/hub_outgoing_message_hook" },
		{ "POST", "hubs/hooks/hub_outgoing_message_hook/1/resolve" }, { "POST", "hubs/hooks/hub_outgoing_message_hook/1/reject" },
		{ "POST", "hubs/hooks/hub_outgoing_message_hook/99999999999999999999/resolve" },
		{ "POST", "hubs/hooks/hub_outgoing_message_hook/-1/resolve" },
		{ "POST", "queue/hooks/queue_add_bundle_hook" }, { "POST", "menus/hooks/hub_user_list_menuitems" },
		{ "POST", "menus/hub_user/list_grouped" }, { "POST", "menus/hub_user/select" },
		{ "POST", "menus/transfers/list_grouped" }, { "POST", "menus/transfers/select" },
		{ "POST", "menus/queue_file/select" }, { "POST", "menus/private_chat_message_highlight/list_grouped" },
		{ "POST", "menus/nothing/select" }, { "POST", "extensions" }, { "POST", "extensions/download" },
	};

	for(const auto& t: targets) {
		for(const auto& b: bodies) {
			const auto r = s.call(t.first, t.second, b);
			ASSERT_FALSE(r.is_null()) << t.first << " " << t.second << " " << b.dump().substr(0, 80);
			const int code = r["code"];
			EXPECT_TRUE(code == 200 || code == 204 || (code >= 400 && code < 500) || code == 501) << t.first << " " << t.second << " " << b.dump().substr(0, 80) << " -> " << code;
		}
	}

	// Still working afterwards.
	EXPECT_EQ(200, s.call("GET", "extensions")["code"]);
}
