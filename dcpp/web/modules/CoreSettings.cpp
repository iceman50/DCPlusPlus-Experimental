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
#include <dcpp/web/modules/CoreSettings.h>

#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/connectivity/ConnectivityManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/search/SearchManager.h>
#include <dcpp/settings/SettingsManager.h>

#include <limits>
#include <map>
#include <memory>

namespace dcpp {
namespace web {
namespace CoreSettings {

namespace {

typedef ApiSettingItem::Type Type;
typedef SettingsManager SM;

/** One of the client's settings. */
class CoreSettingItem : public ApiSettingItem {
public:
	CoreSettingItem(const std::string& name, int key, Type type, const std::string& title) :
		ApiSettingItem(name, type, title), key(key) { }

	json getValue() const override {
		auto* sm = SM::getInstance();
		switch(kind()) {
		case STR: return sm->get(static_cast<SM::StrSetting>(key), true);
		case INT: return sm->get(static_cast<SM::IntSetting>(key), true);
		case INT64: return scaled(sm->get(static_cast<SM::Int64Setting>(key), true));
		default: return sm->get(static_cast<SM::BoolSetting>(key), true);
		}
	}

	json getDefaultValue() const override {
		auto* sm = SM::getInstance();
		switch(kind()) {
		case STR: return sm->getDefault(static_cast<SM::StrSetting>(key));
		case INT: return sm->getDefault(static_cast<SM::IntSetting>(key));
		case INT64: return scaled(sm->getDefault(static_cast<SM::Int64Setting>(key)));
		default: return sm->getDefault(static_cast<SM::BoolSetting>(key));
		}
	}

	void setValue(const json& v) override {
		auto* sm = SM::getInstance();
		switch(kind()) {
		case STR: sm->set(static_cast<SM::StrSetting>(key), v.get<std::string>()); break;
		case INT: sm->set(static_cast<SM::IntSetting>(key), v.get<int>()); break;
		case INT64: sm->set(static_cast<SM::Int64Setting>(key), v.get<int64_t>() * scale); break;
		default: sm->set(static_cast<SM::BoolSetting>(key), v.get<bool>()); break;
		}
	}

	void setDefaultValue(const json& v) override {
		auto* sm = SM::getInstance();
		switch(kind()) {
		case STR: sm->setDefault(static_cast<SM::StrSetting>(key), v.get<std::string>()); break;
		case INT: sm->setDefault(static_cast<SM::IntSetting>(key), v.get<int>()); break;
		case INT64: sm->setDefault(static_cast<SM::Int64Setting>(key), v.get<int64_t>() * scale); break;
		default: sm->setDefault(static_cast<SM::BoolSetting>(key), v.get<bool>() ? 1 : 0); break;
		}
	}

	void unset() override {
		SM::getInstance()->unset(static_cast<size_t>(key));
	}

	// The connection settings the automatic detection chooses for itself.
	bool usingAutoValue(bool force) const override {
		return autoConnection && (force || SM::getInstance()->get(SM::AUTO_DETECT_CONNECTION, true));
	}

	json getAutoValue() const override {
		// The ports are those the client listens on.
		const std::string* port = nullptr;
		if(key == SM::TCP_PORT && ConnectionManager::getInstance()) {
			port = &ConnectionManager::getInstance()->getPort();
		} else if(key == SM::TLS_PORT && ConnectionManager::getInstance()) {
			port = &ConnectionManager::getInstance()->getSecurePort();
		} else if(key == SM::UDP_PORT && SearchManager::getInstance()) {
			port = &SearchManager::getInstance()->getPort();
		}
		if(port && !port->empty()) {
			return Util::toInt(*port);
		}

		auto* cm = ConnectivityManager::getInstance();
		if(!cm) {
			return getValue();
		}
		switch(kind()) {
		case STR: return cm->get(static_cast<SM::StrSetting>(key));
		case INT: return cm->get(static_cast<SM::IntSetting>(key));
		case BOOL: return cm->get(static_cast<SM::BoolSetting>(key));
		default: return getValue();
		}
	}

	unsigned effect = EFFECT_NONE;
	bool autoConnection = false;
	/** For a 64 bit setting: how many of its units make one of the API's. */
	int64_t scale = 1;

	// For building the table.
	CoreSettingItem& opt() { optional = true; return *this; }
	CoreSettingItem& range(int lo, int hi) { minMax.min = lo; minMax.max = hi; return *this; }
	CoreSettingItem& min(int lo) { minMax.min = lo; return *this; }
	CoreSettingItem& unit(const std::string& u) { title += " (" + u + ")"; return *this; }
	CoreSettingItem& fx(unsigned e) { effect = e; return *this; }
	CoreSettingItem& options(std::initializer_list<EnumOption> list) { enumOptions = list; return *this; }
	CoreSettingItem& detected() { autoConnection = true; return *this; }

private:
	enum Kind { STR, INT, BOOL, INT64 };
	Kind kind() const {
		if(key < static_cast<int>(SM::INT_FIRST)) return STR;
		if(key < static_cast<int>(SM::BOOL_FIRST)) return INT;
		return key < static_cast<int>(SM::INT64_FIRST) ? BOOL : INT64;
	}

	/** Rounded up, so a limit smaller than one unit doesn't read as no limit. */
	int scaled(int64_t value) const {
		const auto units = value / scale + (value % scale > 0 ? 1 : 0);
		return static_cast<int>((std::min)(units, static_cast<int64_t>((std::numeric_limits<int>::max)())));
	}

	const int key;
};

/** A setting of the web API that this client doesn't have: it keeps what it is given while the server runs, and nothing uses it. */
class UnusedSettingItem : public JsonSettingItem {
public:
	UnusedSettingItem(const std::string& name, Type type, const std::string& title, const json& defaultValue) :
		JsonSettingItem(name, type, title, defaultValue) {
		help = "This client has no such setting: the value is kept only until the web server stops, and nothing uses it.";
	}

	UnusedSettingItem& opt() { optional = true; return *this; }
	UnusedSettingItem& range(int lo, int hi) { minMax.min = lo; minMax.max = hi; return *this; }
	UnusedSettingItem& min(int lo) { minMax.min = lo; return *this; }
	UnusedSettingItem& unit(const std::string& u) { title += " (" + u + ")"; return *this; }
	UnusedSettingItem& options(std::initializer_list<EnumOption> list) { enumOptions = list; return *this; }
};

class Table {
public:
	Table() {
		build();
	}

	ApiSettingItem* find(const std::string& key) const {
		auto i = items.find(key);
		return i == items.end() ? nullptr : i->second.get();
	}

private:
	std::map<std::string, std::unique_ptr<ApiSettingItem>> items;

	template<class T>
	T& add(T* item) {
		items[item->name] = std::unique_ptr<ApiSettingItem>(item);
		return *item;
	}

	CoreSettingItem& str(const char* key, SM::StrSetting s, const char* title, Type type = ApiSettingItem::TYPE_STRING) {
		return add(new CoreSettingItem(key, s, type, title));
	}
	CoreSettingItem& num(const char* key, SM::IntSetting s, const char* title) {
		return add(new CoreSettingItem(key, s, ApiSettingItem::TYPE_NUMBER, title)).range(0, (std::numeric_limits<int>::max)());
	}
	CoreSettingItem& flag(const char* key, SM::BoolSetting s, const char* title) {
		return add(new CoreSettingItem(key, s, ApiSettingItem::TYPE_BOOLEAN, title));
	}
	CoreSettingItem& big(const char* key, SM::Int64Setting s, const char* title, int64_t scale) {
		auto& item = add(new CoreSettingItem(key, s, ApiSettingItem::TYPE_NUMBER, title)).range(0, (std::numeric_limits<int>::max)());
		item.scale = scale;
		return item;
	}

	UnusedSettingItem& unusedStr(const char* key, const char* title, const std::string& def = std::string(), Type type = ApiSettingItem::TYPE_STRING) {
		return add(new UnusedSettingItem(key, type, title, def));
	}
	UnusedSettingItem& unusedNum(const char* key, const char* title, int def) {
		return add(new UnusedSettingItem(key, ApiSettingItem::TYPE_NUMBER, title, def)).min(0);
	}
	UnusedSettingItem& unusedFlag(const char* key, const char* title, bool def) {
		return add(new UnusedSettingItem(key, ApiSettingItem::TYPE_BOOLEAN, title, def));
	}

	void build();
};

void Table::build() {
	typedef ApiSettingItem::EnumOption Opt;
	const unsigned conn = EFFECT_CONNECTIVITY, proxy = EFFECT_PROXY, share = EFFECT_SHARE;
	const int top = (std::numeric_limits<int>::max)();

	// ---- Profile
	add(new UnusedSettingItem("setting_profile", ApiSettingItem::TYPE_NUMBER, "Settings profile", 0)).options({
		Opt{ 0, "Normal" }, Opt{ 1, "Public hubs (RAR)" }, Opt{ 2, "Local network (LAN)" } });
	str("nick", SM::NICK, "Nickname");
	str("description", SM::DESCRIPTION, "Description").opt();
	str("email", SM::EMAIL, "E-mail", ApiSettingItem::TYPE_EMAIL).opt();
	str("language_file", SM::LANGUAGE, "Language").opt();

	{
		auto& up = str("upload_speed", SM::UPLOAD_SPEED, "Connection speed, upload");
		auto& down = unusedStr("download_speed", "Connection speed, download", SM::connectionSpeeds.empty() ? std::string() : SM::connectionSpeeds[0]);
		for(const auto& speed: SM::connectionSpeeds) {
			up.enumOptions.push_back(Opt{ speed, speed });
			down.enumOptions.push_back(Opt{ speed, speed });
		}
		up.unit("Mbit/s");
		down.unit("Mbit/s");
	}

	str("away_message", SM::DEFAULT_AWAY_MESSAGE, "Default away message", ApiSettingItem::TYPE_TEXT).opt();
	num("away_idle_time", SM::AWAY_IDLE, "Set away when idle for").unit("minutes");
	flag("away_no_bots", SM::NO_AWAYMSG_TO_BOTS, "Don't send the away message to bots");

	// ---- Appearance
	unusedFlag("format_release_names", "Format release names in chat", true);
	unusedFlag("format_dupes_chat", "Show items that are already shared or queued in chat", true);
	unusedFlag("format_dupes_filelist", "Show items that are already shared or queued in file lists", true);
	unusedFlag("format_dupes_search", "Show items that are already shared or queued in search results", true);
	unusedFlag("use_main_chat_notify", "Show notifications of the hub's main chat", false);
	flag("show_joins", SM::SHOW_JOINS, "Show joins and parts in chat");
	flag("fav_show_joins", SM::FAV_SHOW_JOINS, "Show joins and parts of favorite users in chat");

	// ---- Downloads
	str("download_directory", SM::DOWNLOAD_DIRECTORY, "Default download directory", ApiSettingItem::TYPE_DIRECTORY_PATH);
	flag("segmented_downloads", SM::SEGMENTED_DL, "Download files in segments");
	unusedNum("min_segment_size", "Minimum segment size", 1024).range(1024, top).unit("KiB");
	unusedFlag("allow_slow_overlap", "Overlap the chunks of slow sources", true);
	unusedFlag("finished_remove_exit", "Remove finished downloads when the client exits", false);
	unusedFlag("use_partial_sharing", "Share partially downloaded files", true);

	flag("dont_download_shared", SM::DONT_DL_ALREADY_SHARED, "Don't download files that are already shared");
	flag("dont_download_queued", SM::DONT_DL_ALREADY_QUEUED, "Don't download files that are already queued");
	unusedNum("download_dupe_min_size", "Smallest file to check for duplicates", 0).unit("KiB");
	unusedStr("download_skiplist", "Don't download files that match", std::string()).opt();
	unusedFlag("download_skiplist_regex", "Use regular expressions in the list", false);

	unusedFlag("auto_add_sources", "Add sources from search results to files that match", true);
	flag("alt_search_auto", SM::AUTO_SEARCH, "Search for alternate sources automatically");
	unusedNum("alt_search_min_interval", "Smallest interval between searches for alternates", 15).range(5, top).unit("minutes");
	num("alt_search_max_sources", SM::AUTO_SEARCH_LIMIT, "Stop searching for alternates when a file has this many sources");
	unusedNum("max_sources_match_queue", "Most sources to add when matching the queue", 5);
	unusedFlag("allow_match_full_list", "Match the queue with whole file lists", true);

	// ---- Proxies
	str("http_proxy", SM::HTTP_PROXY, "HTTP proxy", ApiSettingItem::TYPE_URL).opt().fx(proxy);
	num("outgoing_mode", SM::OUTGOING_CONNECTIONS, "Outgoing connections").range(0, 1).options({ Opt{ 0, "Direct" }, Opt{ 1, "SOCKS5" } }).fx(proxy);
	str("socks_server", SM::SOCKS_SERVER, "SOCKS5 server").opt().fx(proxy);
	str("socks_user", SM::SOCKS_USER, "SOCKS5 user name").opt().fx(proxy);
	str("socks_password", SM::SOCKS_PASSWORD, "SOCKS5 password", ApiSettingItem::TYPE_PASSWORD).opt().fx(proxy);
	num("socks_port", SM::SOCKS_PORT, "SOCKS5 port").range(1, 65535).fx(proxy);
	flag("socks_resolve", SM::SOCKS_RESOLVE, "Resolve host names through the proxy").fx(proxy);

	// ---- Connectivity
	const std::initializer_list<Opt> modes = { Opt{ -1, "Disabled" }, Opt{ 0, "Active mode" }, Opt{ 1, "Active mode (UPnP)" }, Opt{ 2, "Passive mode" } };
	flag("connection_auto_v4", SM::AUTO_DETECT_CONNECTION, "Detect the connection settings automatically").fx(conn);
	str("connection_bind_v4", SM::BIND_ADDRESS, "IPv4 bind address").opt().fx(conn).detected();
	num("connection_mode_v4", SM::INCOMING_CONNECTIONS, "IPv4 incoming connections").range(SM::INCOMING_DISABLED, SM::INCOMING_LAST).options(modes).fx(conn).detected();
	str("connection_ip_v4", SM::EXTERNAL_IP, "IPv4 external address").opt().fx(conn).detected();
	unusedFlag("connection_update_ip_v4", "Update the IPv4 address from the router", true);
	flag("connection_ip_override_v4", SM::NO_IP_OVERRIDE, "Use the IPv4 address given even if a hub reports another").fx(conn).detected();

	unusedFlag("connection_auto_v6", "Detect the IPv6 connection automatically", true);
	str("connection_bind_v6", SM::BIND_ADDRESS6, "IPv6 bind address").opt().fx(conn).detected();
	num("connection_mode_v6", SM::INCOMING_CONNECTIONS6, "IPv6 incoming connections").range(SM::INCOMING_DISABLED, SM::INCOMING_LAST).options(modes).fx(conn).detected();
	str("connection_ip_v6", SM::EXTERNAL_IP6, "IPv6 external address").opt().fx(conn).detected();
	unusedFlag("connection_update_ip_v6", "Update the IPv6 address from the router", true);
	flag("connection_ip_override_v6", SM::NO_IP_OVERRIDE6, "Use the IPv6 address given even if a hub reports another").fx(conn).detected();

	num("tcp_port", SM::TCP_PORT, "TCP port").range(0, 65535).fx(conn).detected();
	num("udp_port", SM::UDP_PORT, "UDP port").range(0, 65535).fx(conn).detected();
	num("tls_port", SM::TLS_PORT, "TLS port").range(0, 65535).fx(conn).detected();
	str("preferred_port_mapper", SM::MAPPER, "Preferred port mapper").opt().fx(conn).detected();

	// ---- Download limits
	unusedFlag("download_auto_limits", "Choose the download limits automatically", false);
	num("download_slots", SM::DOWNLOAD_SLOTS, "Download slots").range(0, 250);
	num("download_max_start_speed", SM::MAX_DOWNLOAD_SPEED, "Don't start downloads from users faster than").unit("KiB/s");
	unusedNum("download_highest_prio_slots", "Extra download slots for files of the highest priority", 0).range(0, 100);

	unusedStr("prio_high_files", "Files that get high priority", std::string()).opt();
	unusedFlag("prio_high_files_regex", "Use regular expressions in the list", false);
	num("prio_highest_size", SM::PRIO_HIGHEST_SIZE, "Files up to this size get the highest priority").unit("KiB");
	num("prio_high_size", SM::PRIO_HIGH_SIZE, "Files up to this size get high priority").unit("KiB");
	num("prio_normal_size", SM::PRIO_NORMAL_SIZE, "Files up to this size get normal priority").unit("KiB");
	unusedFlag("prio_high_files_to_highest", "Give file lists the highest priority", false);
	unusedFlag("prio_auto_default", "Use automatic priority for new files", false);

	// ---- Upload limits
	unusedFlag("upload_auto_limits", "Choose the upload limits automatically", false);
	num("upload_auto_grant_speed", SM::MIN_UPLOAD_SPEED, "Give extra slots to users getting less than").unit("KiB/s");
	unusedNum("upload_max_granted", "Most extra slots to give by speed", 3);
	num("upload_slots", SM::SLOTS, "Upload slots").range(1, 250);
	num("upload_minislot_size", SM::SET_MINISLOT_SIZE, "Files up to this size use the small file slots").range(64, top).unit("KiB");
	unusedStr("upload_minislot_ext", "Extensions that use the small file slots", std::string()).opt();

	num("mcn_down", SM::MAX_MCN_DOWNLOADS, "Download connections per user").range(0, 100);
	num("mcn_up", SM::MAX_MCN_UPLOADS, "Upload connections per user").range(0, 100);
	unusedFlag("mcn_auto_limits", "Choose the connections per user automatically", false);

	// ---- Rate limits
	num("upload_limit_main", SM::MAX_UPLOAD_SPEED_MAIN, "Upload limit").unit("KiB/s");
	num("download_limit_main", SM::MAX_DOWNLOAD_SPEED_MAIN, "Download limit").unit("KiB/s");
	flag("limit_use_alt", SM::TIME_DEPENDENT_THROTTLE, "Use alternate limits at certain hours");
	num("limit_alt_start_hour", SM::BANDWIDTH_LIMIT_START, "Alternate limits start at hour").range(0, 24);
	num("limit_alt_end_hour", SM::BANDWIDTH_LIMIT_END, "Alternate limits end at hour").range(0, 24);
	num("limit_ul_alt_max", SM::MAX_UPLOAD_SPEED_ALTERNATE, "Alternate upload limit").unit("KiB/s");
	num("limit_dl_alt_max", SM::MAX_DOWNLOAD_SPEED_ALTERNATE, "Alternate download limit").unit("KiB/s");
	unusedFlag("limit_use_with_auto_values", "Use the limits also with automatic values", false);

	// ---- Hashing and refresh
	num("max_hash_speed", SM::MAX_HASH_SPEED, "Hashing speed limit").unit("MiB/s");
	num("max_total_hashers", SM::HASHING_THREADS, "Files hashed at the same time").range(SM::HASHING_THREADS_MIN, SM::HASHING_THREADS_MAX);
	num("max_volume_hashers", SM::MAX_HASH_VOLUMES, "Drives hashed at the same time").range(SM::MAX_HASH_VOLUMES_MIN, SM::MAX_HASH_VOLUMES_MAX);

	num("refresh_time", SM::AUTO_REFRESH_TIME, "Refresh the share every").unit("minutes");
	unusedNum("refresh_time_incoming", "Refresh the incoming folders every", 0).unit("minutes");
	unusedFlag("refresh_startup", "Refresh the share at startup", false);
	unusedFlag("refresh_threading", "Refresh with several threads", false);

	// ---- Share
	unusedStr("share_skiplist", "Don't share files that match", std::string()).opt();
	unusedFlag("share_skiplist_regex", "Use regular expressions in the list", false);
	flag("share_hidden", SM::SHARE_HIDDEN, "Share hidden files and folders").fx(share);
	unusedFlag("share_no_empty_dirs", "Don't share empty folders", false);
	flag("share_no_zero_byte", SM::SKIP_ZERO_BYTE, "Don't share empty files").fx(share);
	big("share_max_size", SM::SHARING_SKIPLIST_MAXSIZE, "Don't share files bigger than", 1024 * 1024).unit("MiB").fx(share);
	flag("share_follow_symlinks", SM::FOLLOW_LINKS, "Follow symbolic links").fx(share);

	// ---- Logging
	str("log_directory", SM::LOG_DIRECTORY, "Log directory", ApiSettingItem::TYPE_DIRECTORY_PATH);
	flag("log_main", SM::LOG_MAIN_CHAT, "Log hub chat");
	str("log_main_file", SM::LOG_FILE_MAIN_CHAT, "Hub chat log file");
	str("log_main_format", SM::LOG_FORMAT_MAIN_CHAT, "Hub chat log format");
	flag("log_pm", SM::LOG_PRIVATE_CHAT, "Log private chat");
	str("log_pm_file", SM::LOG_FILE_PRIVATE_CHAT, "Private chat log file");
	str("log_pm_format", SM::LOG_FORMAT_PRIVATE_CHAT, "Private chat log format");
	flag("log_downloads", SM::LOG_DOWNLOADS, "Log downloads");
	str("log_downloads_file", SM::LOG_FILE_DOWNLOAD, "Download log file");
	str("log_downloads_format", SM::LOG_FORMAT_POST_DOWNLOAD, "Download log format");
	flag("log_uploads", SM::LOG_UPLOADS, "Log uploads");
	str("log_uploads_file", SM::LOG_FILE_UPLOAD, "Upload log file");
	str("log_uploads_format", SM::LOG_FORMAT_POST_UPLOAD, "Upload log format");
	flag("log_syslog", SM::LOG_SYSTEM, "Log system messages");
	str("log_syslog_file", SM::LOG_FILE_SYSTEM, "System log file");
	str("log_syslog_format", SM::LOG_FORMAT_SYSTEM, "System log format");
	flag("log_status", SM::LOG_STATUS_MESSAGES, "Log status messages");
	str("log_status_file", SM::LOG_FILE_STATUS, "Status message log file");
	str("log_status_format", SM::LOG_FORMAT_STATUS, "Status message log format");
	flag("log_list_transfers", SM::LOG_FILELIST_TRANSFERS, "Log file list transfers");
	unusedFlag("single_log_per_cid", "Keep one private chat log for each user, whatever the hub", false);

	// ---- Events
	unusedFlag("report_uploads", "Show finished uploads in the event log", false);
	unusedFlag("report_downloads", "Show finished downloads in the event log", false);
	unusedFlag("report_search_alternates", "Show alternate source searches in the event log", false);
	unusedFlag("report_added_sources", "Show added sources in the event log", false);
	unusedFlag("report_blocked_share", "Show files and folders left out of the share in the event log", false);
	flag("report_hashed_files", SM::LOG_HASHED_FILES, "Show hashed files in the event log");
	unusedFlag("report_scheduled_refreshes", "Show scheduled share refreshes in the event log", false);
	unusedFlag("report_filelist_dupes", "Show duplicate files of file lists in the event log", false);
	unusedFlag("report_ignored_messages", "Show ignored messages in the event log", false);

	// ---- Histories
	num("history_search_max", SM::SEARCH_HISTORY, "Search strings to remember");
	unusedFlag("history_search_clear_exit", "Forget the search strings when the client exits", false);
	unusedNum("history_download_max", "Download locations to remember", 10);
	unusedFlag("history_download_clear_exit", "Forget the download locations when the client exits", false);
	num("history_chat_log_lines", SM::PM_LAST_LOG_LINES, "Lines of the log to show when a private chat opens");
	unusedNum("history_pm_messages", "Messages to keep in each private chat", 500);
	unusedNum("history_hub_messages", "Messages to keep in each hub chat", 500);
	unusedNum("history_log_messages", "Messages to keep in the event log", 500);
	unusedNum("history_hub_sessions", "Hubs to remember", 10);
	unusedNum("history_pm_sessions", "Private chats to remember", 10);
	unusedNum("history_filelist_sessions", "File lists to remember", 10);

	// ---- Advanced
	num("socket_read_buffer", SM::SOCKET_IN_BUFFER, "Socket read buffer").unit("B");
	num("socket_write_buffer", SM::SOCKET_OUT_BUFFER, "Socket write buffer").unit("B");
	num("buffer_size", SM::BUFFER_SIZE, "File write buffer").unit("KiB");
	flag("compress_transfers", SM::COMPRESS_TRANSFERS, "Compress transfers");
	num("max_compression", SM::MAX_COMPRESSION, "Compression level").range(0, 9);
	unusedNum("bloom_mode", "Share filter mode", 1).range(0, 2).options({ Opt{ 0, "Disabled" }, Opt{ 1, "Enabled" }, Opt{ 2, "Automatic" } });

	unusedNum("min_search_interval", "Smallest interval between searches", 10).range(5, 1000).unit("seconds");
	flag("disconnect_offline_users", SM::AUTO_KICK, "Disconnect users who leave the hub");
	str("nmdc_encoding", SM::NMDC_ENCODING, "Character set of NMDC hubs");
	flag("auto_follow_redirects", SM::AUTO_FOLLOW, "Follow redirects from hubs");
	unusedFlag("disconnect_hubs_noreg", "Disconnect from hubs that don't let a registered user in", false);
	unusedFlag("wizard_pending", "Show the setup wizard", false);

	unusedFlag("use_default_cert_paths", "Use the default certificate locations", true);
	str("tls_certificate_file", SM::TLS_CERTIFICATE_FILE, "Own certificate file", ApiSettingItem::TYPE_EXISTING_FILE_PATH).opt();
	str("tls_private_key_file", SM::TLS_PRIVATE_KEY_FILE, "Private key file", ApiSettingItem::TYPE_EXISTING_FILE_PATH).opt();
	flag("always_ccpm", SM::ALWAYS_CCPM, "Always use direct private chat connections");
	flag("tls_allow_untrusted_clients", SM::ALLOW_UNTRUSTED_CLIENTS, "Allow encrypted connections from untrusted clients");
	flag("tls_allow_untrusted_hubs", SM::ALLOW_UNTRUSTED_HUBS, "Allow encrypted connections to untrusted hubs");
	unusedNum("tls_mode", "Encrypted transfers", 1).range(0, 2).options({ Opt{ 0, "Disabled" }, Opt{ 1, "Enabled" }, Opt{ 2, "Forced" } });
}

const Table& table() {
	static const Table t;
	return t;
}

}

ApiSettingItem* find(const std::string& key) {
	return SM::getInstance() ? table().find(key) : nullptr;
}

bool isCore(const ApiSettingItem& item) {
	return table().find(item.name) == &item;
}

unsigned getEffect(const ApiSettingItem& item) {
	if(auto* core = dynamic_cast<const CoreSettingItem*>(&item)) {
		return core->effect;
	}
	return EFFECT_NONE;
}

void save() {
	if(auto* sm = SM::getInstance()) {
		sm->save();
	}
}

}
}
}
