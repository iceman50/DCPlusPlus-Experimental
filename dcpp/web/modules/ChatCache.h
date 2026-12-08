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

#ifndef DCPLUSPLUS_DCPP_WEB_CHAT_CACHE_H
#define DCPLUSPLUS_DCPP_WEB_CHAT_CACHE_H

#include <dcpp/events/LogManagerListener.h>
#include <dcpp/web/api/HookService.h>
#include <dcpp/web/api/Json.h>

#include <atomic>
#include <ctime>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

/** A part of a message that the web UI draws specially: a link, a release name, a mention of the user's nick. Positions are bytes of the UTF-8 text. */
struct ChatHighlight {
	enum Type { LINK_URL, LINK_TEXT, USER, BOLD };

	uint32_t id;
	size_t start;
	size_t end;
	std::string text;
	Type type;
	std::string tag;
	/** For a magnet link of a file: its hash and name. */
	std::string tth;
	std::string fileName;
};

/** One message of a hub or private chat: either something somebody wrote or a status line. */
class ChatEntry {
public:
	enum Kind { CHAT, STATUS };

	uint64_t id = 0;
	Kind kind = CHAT;
	time_t time = 0;
	std::string text;
	std::vector<ChatHighlight> highlights;
	std::atomic<bool> read { false };

	// Chat messages. The users are kept as JSON made when the message came, because the core's user
	// objects can't be used afterwards.
	bool thirdPerson = false;
	bool hasMention = false;
	/** Whether the sender is a person (and not a bot or the hub). */
	bool fromUser = true;
	json from, to, replyTo;

	// Status messages.
	LogMessage::Severity severity = LogMessage::SEV_INFO;
	std::string label;
	/** "system", "private", "server", "spam" or "history". */
	std::string statusType = "system";
};

typedef std::shared_ptr<ChatEntry> ChatEntryPtr;

/** A message that starts with a slash is a command, not something to send. */
inline bool isChatCommand(const std::string& text) noexcept { return !text.empty() && text.front() == '/'; }

class Session;
/**
 * Who a chat message is meant for when it answers one session only (a reply to a text command):
 * "session:<id>", or empty for a session that has no socket (the answer couldn't be delivered to it anyway).
 */
std::string chatOwnerId(const Session& session);

/**
 * What a client is told when a message is a command (its text starts with a slash) instead of being sent:
 * { command, args, permissions, owner }. Null for a lone slash.
 */
json chatCommandEvent(const std::string& text, const Session& session);

/**
 * The recent messages of one chat, with ids, read flags and counts. The newest messages stay;
 * the oldest are dropped when there are too many. Thread-safe.
 */
class ChatCache {
public:
	static constexpr size_t defaultMaxMessages = 500;

	explicit ChatCache(size_t maxMessages = defaultMaxMessages) : maxMessages(maxMessages) { }

	/**
	 * @param myNick the user's own nick in the chat, to find mentions ("" for none)
	 * @param read already read (the user wrote it)
	 */
	ChatEntryPtr addChat(const std::string& text, const json& from, const json& to, const json& replyTo,
		bool thirdPerson, bool fromUser, time_t time, const std::string& myNick, bool read);
	/** The same message without keeping it (it has its id); add it with add when it is to be shown. */
	static ChatEntryPtr makeChat(const std::string& text, const json& from, const json& to, const json& replyTo,
		bool thirdPerson, bool fromUser, time_t time, const std::string& myNick, bool read);
	ChatEntryPtr add(ChatEntryPtr entry);

	/**
	 * What the clients that take part in an incoming-message hook make of a message that has come: they may
	 * reject it, or send highlights (parts of the text to draw specially) for it.
	 * @return false when one rejected the message, which is then to be dropped
	 */
	static bool applyIncomingHook(HookService& hooks, const std::string& hookId, int timeoutSeconds, ChatEntry& entry);
	/** @param store false for a message meant for one session only: it gets an id but isn't kept */
	ChatEntryPtr addStatus(const std::string& text, LogMessage::Severity severity, const std::string& type,
		const std::string& label, time_t time, bool store = true);

	/** The newest messages, oldest first. */
	std::vector<ChatEntryPtr> getLast(size_t count) const;
	size_t size() const;

	/** Mark everything read; false when nothing was unread. */
	bool setRead();
	/** Remove all the messages; false when there were none. */
	bool clear();

	/** The counts the API shows: { total, unread: { user, bot, mention, status, verbose } }. */
	json serializeCounts() const;
	/** The highlight with the id, as the API shows it, or null. */
	json findHighlight(uint32_t id) const;

	/** The parts of the text that are links or release names, and (with myNick) mentions of the nick. They don't overlap. */
	static std::vector<ChatHighlight> parseHighlights(const std::string& text, const std::string& myNick);

	/** The message by itself: what an event carries. */
	static json serialize(const ChatEntry& entry);
	/** The message as the lists show it: { "chat_message": ... } or { "log_message": ... }. */
	static json serializeListed(const ChatEntry& entry);
	static json serializeHighlight(const ChatHighlight& highlight);

private:
	const size_t maxMessages;
	mutable std::mutex mutex;
	std::deque<ChatEntryPtr> messages;
};

}
}

#endif
