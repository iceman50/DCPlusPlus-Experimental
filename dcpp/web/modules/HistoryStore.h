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

#ifndef DCPLUSPLUS_DCPP_WEB_HISTORY_STORE_H
#define DCPLUSPLUS_DCPP_WEB_HISTORY_STORE_H

#include <atomic>
#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

/**
 * What the web interface remembers for its input fields and "recent" lists: the texts typed in search and
 * download target fields, and the hubs, chats and file lists opened lately. Kept in its own file.
 */
class HistoryStore {
public:
	typedef std::function<void (const std::string&)> LogF;

	enum StringType {
		STRING_SEARCH_PATTERN,
		STRING_SEARCH_EXCLUDED,
		STRING_DOWNLOAD_TARGET,
		STRING_LAST
	};

	enum RecentType {
		RECENT_HUB,
		RECENT_PRIVATE_CHAT,
		RECENT_FILELIST,
		RECENT_LAST
	};

	struct Recent {
		std::string name;
		std::string description;
		std::string hubUrl;
		/** The CID of the user, for chats and file lists. */
		std::string cid;
		time_t lastOpened = 0;
	};

	static constexpr size_t maxStrings = 25;
	static constexpr size_t maxRecents = 30;

	HistoryStore();

	void setConfigPath(const std::string& path);
	void setLogF(LogF f);
	void load();
	void save();

	/** The word the API uses for the type; "" for none. */
	static const char* stringTypeName(StringType type) noexcept;
	static const char* recentTypeName(RecentType type) noexcept;
	/** @return false when the word is not a type */
	static bool parseStringType(const std::string& name, StringType& type) noexcept;
	static bool parseRecentType(const std::string& name, RecentType& type) noexcept;

	/** Newest first. */
	std::vector<std::string> getStrings(StringType type) const;
	void addString(StringType type, const std::string& value);
	void clearStrings(StringType type);

	/** Newest first. */
	std::vector<Recent> getRecents(RecentType type) const;
	/** Add the entry, or move the existing one for the same place to the front. */
	void addRecent(RecentType type, const Recent& entry);
	/** The entries whose name or address contains the pattern, newest first. */
	std::vector<Recent> searchRecents(RecentType type, const std::string& pattern, size_t maxResults) const;
	void clearRecents(RecentType type);

private:
	static bool sameRecent(RecentType type, const Recent& a, const Recent& b);
	void log(const std::string& message) const;

	mutable std::mutex mutex;
	std::vector<std::string> strings[STRING_LAST];
	std::vector<Recent> recents[RECENT_LAST];

	mutable std::mutex fileMutex;
	std::mutex saveMutex;
	std::string configPath;
	LogF logF;
	std::atomic<bool> dirty { false };
};

}
}

#endif
