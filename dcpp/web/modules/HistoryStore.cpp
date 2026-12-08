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
#include <dcpp/web/modules/HistoryStore.h>

#include <dcpp/core/io/File.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/web/api/Json.h>

#include <algorithm>

namespace dcpp {
namespace web {

namespace {

const int configVersion = 1;

}

HistoryStore::HistoryStore() { }

void HistoryStore::setConfigPath(const std::string& path) {
	std::lock_guard<std::mutex> l(fileMutex);
	configPath = path;
}

void HistoryStore::setLogF(LogF f) {
	std::lock_guard<std::mutex> l(fileMutex);
	logF = std::move(f);
}

void HistoryStore::log(const std::string& message) const {
	LogF f;
	{
		std::lock_guard<std::mutex> l(fileMutex);
		f = logF;
	}
	if(f) {
		f(message);
	}
}

const char* HistoryStore::stringTypeName(StringType type) noexcept {
	switch(type) {
	case STRING_SEARCH_PATTERN: return "search_pattern";
	case STRING_SEARCH_EXCLUDED: return "search_excluded";
	case STRING_DOWNLOAD_TARGET: return "download_target";
	default: return "";
	}
}

const char* HistoryStore::recentTypeName(RecentType type) noexcept {
	switch(type) {
	case RECENT_HUB: return "hub";
	case RECENT_PRIVATE_CHAT: return "private_chat";
	case RECENT_FILELIST: return "filelist";
	default: return "";
	}
}

bool HistoryStore::parseStringType(const std::string& name, StringType& type) noexcept {
	for(int i = 0; i < STRING_LAST; ++i) {
		if(name == stringTypeName(static_cast<StringType>(i))) {
			type = static_cast<StringType>(i);
			return true;
		}
	}
	return false;
}

bool HistoryStore::parseRecentType(const std::string& name, RecentType& type) noexcept {
	for(int i = 0; i < RECENT_LAST; ++i) {
		if(name == recentTypeName(static_cast<RecentType>(i))) {
			type = static_cast<RecentType>(i);
			return true;
		}
	}
	return false;
}

std::vector<std::string> HistoryStore::getStrings(StringType type) const {
	std::lock_guard<std::mutex> l(mutex);
	return strings[type];
}

void HistoryStore::addString(StringType type, const std::string& value) {
	// Every account may add these and they are kept in a file: nothing that long is a search or a folder.
	constexpr size_t maxLength = 4096;
	if(value.empty() || value.size() > maxLength) {
		return;
	}

	{
		std::lock_guard<std::mutex> l(mutex);
		auto& list = strings[type];
		list.erase(std::remove(list.begin(), list.end(), value), list.end());
		list.insert(list.begin(), value);
		if(list.size() > maxStrings) {
			list.resize(maxStrings);
		}
	}
	dirty = true;
}

void HistoryStore::clearStrings(StringType type) {
	{
		std::lock_guard<std::mutex> l(mutex);
		strings[type].clear();
	}
	dirty = true;
}

bool HistoryStore::sameRecent(RecentType type, const Recent& a, const Recent& b) {
	// Hubs are the same place by address; chats and file lists by user.
	return type == RECENT_HUB ? Text::toLower(a.hubUrl) == Text::toLower(b.hubUrl) : a.cid == b.cid;
}

std::vector<HistoryStore::Recent> HistoryStore::getRecents(RecentType type) const {
	std::lock_guard<std::mutex> l(mutex);
	return recents[type];
}

void HistoryStore::addRecent(RecentType type, const Recent& entry) {
	{
		std::lock_guard<std::mutex> l(mutex);
		auto& list = recents[type];
		list.erase(std::remove_if(list.begin(), list.end(), [&](const Recent& r) { return sameRecent(type, r, entry); }), list.end());
		list.insert(list.begin(), entry);
		if(list.size() > maxRecents) {
			list.resize(maxRecents);
		}
	}
	dirty = true;
}

std::vector<HistoryStore::Recent> HistoryStore::searchRecents(RecentType type, const std::string& pattern, size_t maxResults) const {
	const auto needle = Text::toLower(pattern);

	std::vector<Recent> ret;
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& r: recents[type]) {
		if(ret.size() >= maxResults) {
			break;
		}

		if(Text::toLower(r.name).find(needle) != std::string::npos || Text::toLower(r.hubUrl).find(needle) != std::string::npos) {
			ret.push_back(r);
		}
	}
	return ret;
}

void HistoryStore::clearRecents(RecentType type) {
	{
		std::lock_guard<std::mutex> l(mutex);
		recents[type].clear();
	}
	dirty = true;
}

void HistoryStore::load() {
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
		if(parsed.value("version", 0) > configVersion) {
			throw std::invalid_argument("Config version is not supported");
		}

		std::lock_guard<std::mutex> l(mutex);
		for(auto& list: strings) list.clear();
		for(auto& list: recents) list.clear();

		const auto stringsJson = parsed.find("strings");
		if(stringsJson != parsed.end() && stringsJson->is_object()) {
			for(int i = 0; i < STRING_LAST; ++i) {
				const auto list = stringsJson->find(stringTypeName(static_cast<StringType>(i)));
				if(list == stringsJson->end() || !list->is_array()) {
					continue;
				}

				for(const auto& s: *list) {
					if(s.is_string() && strings[i].size() < maxStrings) {
						strings[i].push_back(s.get<std::string>());
					}
				}
			}
		}

		const auto recentsJson = parsed.find("recents");
		if(recentsJson != parsed.end() && recentsJson->is_object()) {
			for(int i = 0; i < RECENT_LAST; ++i) {
				const auto list = recentsJson->find(recentTypeName(static_cast<RecentType>(i)));
				if(list == recentsJson->end() || !list->is_array()) {
					continue;
				}

				for(const auto& e: *list) {
					if(!e.is_object() || recents[i].size() >= maxRecents) {
						continue;
					}

					Recent r;
					r.name = e.value("name", std::string());
					r.description = e.value("description", std::string());
					r.hubUrl = e.value("hub_url", std::string());
					r.cid = e.value("cid", std::string());
					r.lastOpened = e.value("last_opened", static_cast<time_t>(0));
					recents[i].push_back(r);
				}
			}
		}
	} catch(const std::exception& e) {
		log("Failed to load the web history from " + path + ": " + e.what());
	}
}

void HistoryStore::save() {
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

	json stringsJson = json::object();
	json recentsJson = json::object();
	{
		std::lock_guard<std::mutex> l(mutex);
		for(int i = 0; i < STRING_LAST; ++i) {
			stringsJson[stringTypeName(static_cast<StringType>(i))] = strings[i];
		}

		for(int i = 0; i < RECENT_LAST; ++i) {
			auto list = json::array();
			for(const auto& r: recents[i]) {
				list.push_back({
					{ "name", r.name },
					{ "description", r.description },
					{ "hub_url", r.hubUrl },
					{ "cid", r.cid },
					{ "last_opened", r.lastOpened }
				});
			}
			recentsJson[recentTypeName(static_cast<RecentType>(i))] = list;
		}
	}

	const json data = { { "version", configVersion }, { "strings", stringsJson }, { "recents", recentsJson } };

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
			logF("Failed to save the web history to " + path + ": " + e.what());
		}
	}
}

}
}
