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

#ifndef DCPLUSPLUS_DCPP_WEB_SERVER_SETTINGS_H
#define DCPLUSPLUS_DCPP_WEB_SERVER_SETTINGS_H

#include <dcpp/web/api/ApiSettingItem.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace dcpp {
namespace web {

/**
 * The web server's own settings, kept in web-server.json and shown through the settings API under the
 * keys the stock web UI knows. The ports and bind addresses are the defaults for a server that only
 * this computer can reach; a user who wants other devices to connect changes the bind address.
 */
class WebServerSettings {
public:
	enum Key {
		PLAIN_PORT,
		PLAIN_BIND,

		TLS_PORT,
		TLS_BIND,

		TLS_CERT_PATH,
		TLS_CERT_KEY_PATH,

		SERVER_THREADS,
		EXTENSION_ENGINES,

		DEFAULT_SESSION_IDLE_TIMEOUT,
		PING_INTERVAL,
		PING_TIMEOUT,

		EXTENSIONS_DEBUG_MODE,
		EXTENSIONS_INIT_TIMEOUT,
		EXTENSIONS_AUTO_UPDATE,

		SHARE_FILE_VALIDATION_HOOK_TIMEOUT,
		SHARE_DIRECTORY_VALIDATION_HOOK_TIMEOUT,
		NEW_SHARE_FILE_VALIDATION_HOOK_TIMEOUT,
		NEW_SHARE_DIRECTORY_VALIDATION_HOOK_TIMEOUT,

		OUTGOING_CHAT_MESSAGE_HOOK_TIMEOUT,
		INCOMING_CHAT_MESSAGE_HOOK_TIMEOUT,

		QUEUE_ADD_BUNDLE_FILE_HOOK_TIMEOUT,
		QUEUE_ADD_BUNDLE_HOOK_TIMEOUT,
		QUEUE_ADD_SOURCE_HOOK_TIMEOUT,
		QUEUE_FILE_FINISHED_HOOK_TIMEOUT,
		QUEUE_BUNDLE_FINISHED_HOOK_TIMEOUT,

		FILELIST_LOAD_DIRECTORY_HOOK_TIMEOUT,
		FILELIST_LOAD_FILE_HOOK_TIMEOUT,

		OUTGOING_HUB_COMMAND_HOOK_TIMEOUT,
		OUTGOING_UDP_COMMAND_HOOK_TIMEOUT,
		OUTGOING_TCP_COMMAND_HOOK_TIMEOUT,

		SEARCH_INCOMING_USER_RESULT_HOOK_TIMEOUT,

		LIST_MENUITEMS_HOOK_TIMEOUT,

		KEY_LAST
	};

	typedef std::function<void (const std::string&)> LogF;

	WebServerSettings();
	~WebServerSettings();

	WebServerSettings(const WebServerSettings&) = delete;
	WebServerSettings& operator=(const WebServerSettings&) = delete;

	JsonSettingItem& get(Key key) noexcept { return *items[key]; }
	const JsonSettingItem& get(Key key) const noexcept { return *items[key]; }
	JsonSettingItem* find(const std::string& name) noexcept;

	void setLogF(LogF f) { logF = std::move(f); }
	void setConfigPath(const std::string& path) { configPath = path; }
	const std::string& getConfigPath() const noexcept { return configPath; }

	/** Read web-server.json; unknown keys and invalid values are skipped. */
	void load();
	/** Write it if something changed. */
	void save();

	/** The value is already checked (SettingUtils::validateValue). */
	void setValue(ApiSettingItem& item, const json& value);
	void setDefaultValue(ApiSettingItem& item, const json& value);
	void unset(ApiSettingItem& item);

private:
	void add(Key key, JsonSettingItem* item);
	JsonSettingItem* addNumber(Key key, const char* name, const char* title, int value, int min, int max, const char* unit = nullptr);

	std::vector<std::unique_ptr<JsonSettingItem>> items;
	std::vector<std::unique_ptr<JsonSettingItem>> engineFields;
	LogF logF;
	std::string configPath;
	std::atomic<bool> dirty { false };
	std::mutex fileMutex;
	std::mutex saveMutex;
};

}
}

#endif
