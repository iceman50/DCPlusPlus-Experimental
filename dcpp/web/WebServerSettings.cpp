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
#include <dcpp/web/WebServerSettings.h>

#include <dcpp/core/io/File.h>
#include <dcpp/web/api/SettingUtils.h>

namespace dcpp {
namespace web {

namespace {

constexpr int configVersion = 1;
constexpr int maxInt = std::numeric_limits<int>::max();

}

void WebServerSettings::add(Key key, JsonSettingItem* item) {
	if(items.size() <= static_cast<size_t>(key)) {
		items.resize(static_cast<size_t>(key) + 1);
	}
	items[key].reset(item);
}

JsonSettingItem* WebServerSettings::addNumber(Key key, const char* name, const char* title, int value, int min, int max, const char* unit) {
	std::string t = title;
	if(unit) {
		t += std::string(" (") + unit + ")";
	}

	auto item = new JsonSettingItem(name, ApiSettingItem::TYPE_NUMBER, t, value);
	item->minMax = { min, max };
	add(key, item);
	return item;
}

WebServerSettings::WebServerSettings() {
	using T = ApiSettingItem;

	addNumber(PLAIN_PORT, "web_plain_port", "Port", 5600, 0, 65535);
	{
		// "localhost" keeps the server reachable from this computer only until the user chooses otherwise.
		auto bind = new JsonSettingItem("web_plain_bind_address", T::TYPE_STRING, "Bind address", "localhost");
		bind->optional = true;
		add(PLAIN_BIND, bind);
	}

	addNumber(TLS_PORT, "web_tls_port", "Port", 5601, 0, 65535);
	{
		auto bind = new JsonSettingItem("web_tls_bind_address", T::TYPE_STRING, "Bind address", "localhost");
		bind->optional = true;
		add(TLS_BIND, bind);
	}

	{
		auto p = new JsonSettingItem("web_tls_certificate_path", T::TYPE_EXISTING_FILE_PATH, "Certificate path", "");
		p->optional = true;
		add(TLS_CERT_PATH, p);
		auto k = new JsonSettingItem("web_tls_certificate_key_path", T::TYPE_EXISTING_FILE_PATH, "Certificate key path", "");
		k->optional = true;
		add(TLS_CERT_KEY_PATH, k);
	}

	addNumber(SERVER_THREADS, "web_server_threads", "Server threads", 4, 1, 100);

	{
		// Extensions aren't supported by this client; the setting exists so that the web UI's page for it works.
		auto name = new JsonSettingItem("name", T::TYPE_STRING, "Name", "");
		auto command = new JsonSettingItem("command", T::TYPE_STRING, "Command", "");
		command->help = "Multiple commands can specified, separate with \";\". Application will use the first command that is available on the system.";
		auto args = new JsonSettingItem("arguments", T::TYPE_LIST, "Argument", json::array(), T::TYPE_STRING);
		args->optional = true;
		args->help = "Startup arguments to be passed to the engine";
		engineFields.emplace_back(name);
		engineFields.emplace_back(command);
		engineFields.emplace_back(args);

		json defaults = json::array({
			{ { "name", "node" }, { "command", "nodejs;node" }, { "arguments", json::array() } },
			{ { "name", "python3" }, { "command", "python3;python" }, { "arguments", json::array() } },
		});
		auto engines = new JsonSettingItem("extension_engines", T::TYPE_LIST, "Extension engines", defaults, T::TYPE_STRUCT);
		for(const auto& f: engineFields) {
			engines->listFields.push_back(f.get());
		}
		add(EXTENSION_ENGINES, engines);
	}

	addNumber(DEFAULT_SESSION_IDLE_TIMEOUT, "default_idle_timeout", "Default session inactivity timeout", 20, 0, maxInt, "minutes");
	addNumber(PING_INTERVAL, "ping_interval", "Socket ping interval", 30, 1, 10000, "seconds");
	addNumber(PING_TIMEOUT, "ping_timeout", "Socket ping timeout", 10, 1, 10000, "seconds");

	add(EXTENSIONS_DEBUG_MODE, new JsonSettingItem("extensions_debug_mode", T::TYPE_BOOLEAN, "Run extensions in debug mode", false));
	addNumber(EXTENSIONS_INIT_TIMEOUT, "extensions_init_timeout", "Initialization timeout for extensions", 5, 1, 60, "seconds");
	add(EXTENSIONS_AUTO_UPDATE, new JsonSettingItem("extensions_auto_update", T::TYPE_BOOLEAN, "Update extensions automatically", true));

	addNumber(SHARE_FILE_VALIDATION_HOOK_TIMEOUT, "share_file_validation_hook_timeout", "Share file validation", 30, 1, 300, "seconds");
	addNumber(SHARE_DIRECTORY_VALIDATION_HOOK_TIMEOUT, "share_directory_validation_hook_timeout", "Share directory validation", 30, 1, 300, "seconds");
	addNumber(NEW_SHARE_FILE_VALIDATION_HOOK_TIMEOUT, "new_share_file_validation_hook_timeout", "New share file validation", 60, 1, 3600, "seconds");
	addNumber(NEW_SHARE_DIRECTORY_VALIDATION_HOOK_TIMEOUT, "new_share_directory_validation_hook_timeout", "New share directory validation", 60, 1, 3600, "seconds");

	addNumber(OUTGOING_CHAT_MESSAGE_HOOK_TIMEOUT, "outgoing_chat_message_hook_timeout", "Outgoing chat message", 2, 1, 60, "seconds");
	addNumber(INCOMING_CHAT_MESSAGE_HOOK_TIMEOUT, "incoming_chat_message_hook_timeout", "Incoming chat message", 2, 1, 60, "seconds");

	addNumber(QUEUE_ADD_BUNDLE_FILE_HOOK_TIMEOUT, "queue_add_bundle_file_hook_timeout", "Add bundle file", 5, 1, 300, "seconds");
	addNumber(QUEUE_ADD_BUNDLE_HOOK_TIMEOUT, "queue_add_bundle_hook_timeout", "Add bundle", 10, 1, 600, "seconds");
	addNumber(QUEUE_ADD_SOURCE_HOOK_TIMEOUT, "queue_add_source_hook_timeout", "Add queue source", 5, 1, 60, "seconds");
	addNumber(QUEUE_FILE_FINISHED_HOOK_TIMEOUT, "queue_file_finished_hook_timeout", "File downloaded", 60, 1, 3600, "seconds");
	addNumber(QUEUE_BUNDLE_FINISHED_HOOK_TIMEOUT, "queue_bundle_finished_hook_timeout", "Bundle downloaded", 120, 1, 3600, "seconds");

	addNumber(FILELIST_LOAD_DIRECTORY_HOOK_TIMEOUT, "filelist_load_directory_hook_timeout", "Load filelist directory", 5, 1, 3600, "seconds");
	addNumber(FILELIST_LOAD_FILE_HOOK_TIMEOUT, "filelist_load_file_hook_timeout", "Load filelist file", 5, 1, 3600, "seconds");

	addNumber(OUTGOING_HUB_COMMAND_HOOK_TIMEOUT, "outgoing_hub_command_hook_timeout", "Outgoing hub command", 2, 1, 60, "seconds");
	addNumber(OUTGOING_UDP_COMMAND_HOOK_TIMEOUT, "outgoing_udp_command_hook_timeout", "Outgoing UDP command", 2, 1, 60, "seconds");
	addNumber(OUTGOING_TCP_COMMAND_HOOK_TIMEOUT, "outgoing_tcp_command_hook_timeout", "Outgoing TCP command", 2, 1, 60, "seconds");

	addNumber(SEARCH_INCOMING_USER_RESULT_HOOK_TIMEOUT, "search_incoming_user_result_hook_timeout", "Incoming search result", 5, 1, 3600, "seconds");

	addNumber(LIST_MENUITEMS_HOOK_TIMEOUT, "list_menuitems_hook_timeout", "List menu items", 1, 1, 60, "seconds");
}

WebServerSettings::~WebServerSettings() { }

JsonSettingItem* WebServerSettings::find(const std::string& name) noexcept {
	for(auto& i: items) {
		if(i && i->name == name) {
			return i.get();
		}
	}
	return nullptr;
}

void WebServerSettings::setValue(ApiSettingItem& item, const json& value) {
	item.setValue(value);
	dirty = true;
}

void WebServerSettings::setDefaultValue(ApiSettingItem& item, const json& value) {
	item.setDefaultValue(value);
}

void WebServerSettings::unset(ApiSettingItem& item) {
	item.unset();
	dirty = true;
}

void WebServerSettings::load() {
	std::string path;
	{
		std::lock_guard<std::mutex> l(fileMutex);
		path = configPath;
	}
	if(path.empty() || File::getSize(path) < 0) {
		return;
	}

	try {
		auto parsed = json::parse(File(path, File::READ, File::OPEN).read());
		if(parsed.at("version").get<int>() > configVersion) {
			throw std::invalid_argument("Config version " + std::to_string(parsed.at("version").get<int>()) + " is not supported");
		}

		for(const auto& e: parsed.at("settings").items()) {
			auto item = find(e.key());
			if(!item) {
				continue;
			}

			try {
				item->setValue(SettingUtils::validateValue(e.value(), *item));
			} catch(const JsonException& ex) {
				if(logF) {
					logF("Web server setting " + e.key() + " in " + path + " was not used: " + ex.what());
				}
			}
		}
	} catch(const std::exception& e) {
		if(logF) {
			logF("Failed to load the web server settings from " + path + ": " + e.what());
		}
	}
}

void WebServerSettings::save() {
	if(!dirty.exchange(false)) {
		return;
	}

	std::string path;
	{
		std::lock_guard<std::mutex> l(fileMutex);
		path = configPath;
	}
	if(path.empty()) {
		return;
	}

	// Held from taking the copy to writing it: of two saves at once the newer one must be written last.
	std::lock_guard<std::mutex> writing(saveMutex);

	json settings = json::object();
	for(const auto& i: items) {
		if(i && !i->isDefault()) {
			settings[i->name] = i->getValue();
		}
	}

	json data = { { "version", configVersion }, { "settings", settings } };

	std::lock_guard<std::mutex> l(fileMutex);
	try {
		File::ensureDirectory(path);
		const auto temp = path + ".tmp";
		{
			File f(temp, File::WRITE, File::CREATE | File::TRUNCATE);
			f.write(dumpJson(data, 2));
		}
		File::renameFile(temp, path);
	} catch(const std::exception& e) {
		dirty = true;
		if(logF) {
			logF("Failed to save the web server settings to " + path + ": " + e.what());
		}
	}
}

}
}
