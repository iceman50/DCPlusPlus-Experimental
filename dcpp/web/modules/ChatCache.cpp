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
#include <dcpp/web/modules/ChatCache.h>

#include <dcpp/web/modules/EventApi.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>

#include <algorithm>
#include <cstring>

namespace dcpp {
namespace web {

namespace {

std::atomic<uint64_t> messageIdCounter { 1 };
std::atomic<uint32_t> highlightIdCounter { 1 };

bool startsWithNoCase(const std::string& text, size_t pos, const char* prefix) {
	const size_t len = strlen(prefix);
	if(text.size() < pos + len) {
		return false;
	}

	for(size_t i = 0; i < len; ++i) {
		const char c = text[pos + i];
		const char lower = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
		if(lower != prefix[i]) {
			return false;
		}
	}
	return true;
}

bool isLinkStart(const std::string& text, size_t pos) {
	// Not in the middle of a word ("xhttp://")
	if(pos > 0) {
		const unsigned char before = static_cast<unsigned char>(text[pos - 1]);
		if(isalnum(before) || before == '_' || before >= 0x80) {
			return false;
		}
	}

	static const char* const prefixes[] = { "http://", "https://", "ftp://", "magnet:?", "adc://", "adcs://", "dchub://", "nmdcs://", "www." };
	for(auto p: prefixes) {
		if(startsWithNoCase(text, pos, p)) {
			return true;
		}
	}
	return false;
}

bool isLinkEnd(unsigned char c) {
	return c <= ' ' || c == '<' || c == '>' || c == '"';
}

}

std::vector<ChatHighlight> ChatCache::parseHighlights(const std::string& text, const std::string& myNick) {
	std::vector<ChatHighlight> ret;

	// Links
	size_t pos = 0;
	while(pos < text.size()) {
		if(!isLinkStart(text, pos)) {
			++pos;
			continue;
		}

		size_t end = pos;
		while(end < text.size() && !isLinkEnd(static_cast<unsigned char>(text[end]))) {
			++end;
		}

		// Punctuation after a link belongs to the sentence.
		while(end > pos && strchr(".,;:!?)]}'", text[end - 1])) {
			--end;
		}

		// "http://" alone isn't a link.
		if(end > pos + 4) {
			ChatHighlight h;
			h.id = highlightIdCounter++;
			h.start = pos;
			h.end = end;
			h.text = text.substr(pos, end - pos);
			h.type = ChatHighlight::LINK_URL;
			h.tag = startsWithNoCase(text, pos, "magnet:?") ? "magnet" : "url";
			ret.push_back(std::move(h));
		}

		pos = std::max(end, pos + 1);
	}

	// The user's own nick
	if(!myNick.empty()) {
		size_t from = 0;
		size_t found;
		while((found = text.find(myNick, from)) != std::string::npos) {
			const size_t end = found + myNick.size();
			from = end;

			const bool overlaps = std::any_of(ret.begin(), ret.end(), [&](const ChatHighlight& h) {
				return found < h.end && h.start < end;
			});
			if(overlaps) {
				continue;
			}

			ChatHighlight h;
			h.id = highlightIdCounter++;
			h.start = found;
			h.end = end;
			h.text = myNick;
			h.type = ChatHighlight::USER;
			h.tag = "me";
			ret.push_back(std::move(h));
		}
	}

	std::sort(ret.begin(), ret.end(), [](const ChatHighlight& a, const ChatHighlight& b) { return a.start < b.start; });
	return ret;
}

ChatEntryPtr ChatCache::add(ChatEntryPtr entry) {
	std::lock_guard<std::mutex> l(mutex);
	messages.push_back(entry);
	while(messages.size() > maxMessages) {
		messages.pop_front();
	}
	return entry;
}

std::string chatOwnerId(const Session& session) {
	if(!session.getSocket()) {
		return std::string();
	}
	return "session:" + std::to_string(session.getId());
}

json chatCommandEvent(const std::string& text, const Session& session) {
	// Words split at spaces; a word in double quotes keeps its spaces.
	std::vector<std::string> tokens;
	std::string current;
	bool quoted = false, any = false;
	for(const char c: text) {
		if(c == '"') {
			quoted = !quoted;
			any = true;
		} else if(c == ' ' && !quoted) {
			if(any) {
				tokens.push_back(current);
				current.clear();
				any = false;
			}
		} else {
			current += c;
			any = true;
		}
	}
	if(any) {
		tokens.push_back(current);
	}

	if(tokens.empty() || tokens.front().size() < 2) {
		return nullptr;
	}

	const auto command = tokens.front().substr(1);
	tokens.erase(tokens.begin());
	return {
		{ "command", command },
		{ "args", tokens },
		{ "permissions", WebUser::permissionsToStringList(session.getUser()->getPermissions()) },
		{ "owner", chatOwnerId(session) }
	};
}

ChatEntryPtr ChatCache::addChat(const std::string& text, const json& from, const json& to, const json& replyTo,
	bool thirdPerson, bool fromUser, time_t time, const std::string& myNick, bool read)
{
	return add(makeChat(text, from, to, replyTo, thirdPerson, fromUser, time, myNick, read));
}

ChatEntryPtr ChatCache::makeChat(const std::string& text, const json& from, const json& to, const json& replyTo,
	bool thirdPerson, bool fromUser, time_t time, const std::string& myNick, bool read)
{
	auto e = std::make_shared<ChatEntry>();
	e->id = messageIdCounter++;
	e->kind = ChatEntry::CHAT;
	e->time = time;
	e->text = text;
	e->highlights = parseHighlights(text, myNick);
	e->thirdPerson = thirdPerson;
	e->fromUser = fromUser;
	e->from = from;
	e->to = to;
	e->replyTo = replyTo;
	e->read = read;
	e->hasMention = std::any_of(e->highlights.begin(), e->highlights.end(), [](const ChatHighlight& h) {
		return h.type == ChatHighlight::USER;
	});
	return e;
}

bool ChatCache::applyIncomingHook(HookService& hooks, const std::string& hookId, int timeoutSeconds, ChatEntry& entry) {
	if(!hooks.hasSubscribers(hookId)) {
		return true;
	}

	const auto outcome = hooks.fire(hookId, timeoutSeconds, serialize(entry));
	if(outcome.rejected) {
		return false;
	}

	for(const auto& answer: outcome.answers) {
		if(!answer.data.is_object() || !answer.data.contains("highlights") || !answer.data["highlights"].is_array()) {
			continue;
		}

		for(const auto& item: answer.data["highlights"]) {
			if(!item.is_object() || !item.contains("type") || !item["type"].is_string() ||
				!item.contains("start") || !item["start"].is_number_unsigned() ||
				!item.contains("end") || !item["end"].is_number_unsigned())
			{
				continue;
			}

			const auto type = item["type"].get<std::string>();
			const auto start = item["start"].get<size_t>();
			const auto end = item["end"].get<size_t>();
			// A range outside the text (or a type nobody knows) is not drawn.
			if(end > entry.text.size() || end <= start) {
				continue;
			}

			ChatHighlight h;
			if(type == "link_text") h.type = ChatHighlight::LINK_TEXT;
			else if(type == "link_url") h.type = ChatHighlight::LINK_URL;
			else if(type == "bold") h.type = ChatHighlight::BOLD;
			else if(type == "user") h.type = ChatHighlight::USER;
			else continue;

			h.id = highlightIdCounter++;
			h.start = start;
			h.end = end;
			h.text = entry.text.substr(start, end - start);
			h.tag = item.contains("tag") && item["tag"].is_string() ? item["tag"].get<std::string>() : answer.subscriber.id;
			entry.highlights.push_back(h);
		}
	}

	std::sort(entry.highlights.begin(), entry.highlights.end(), [](const ChatHighlight& a, const ChatHighlight& b) { return a.start < b.start; });
	return true;
}

ChatEntryPtr ChatCache::addStatus(const std::string& text, LogMessage::Severity severity, const std::string& type,
	const std::string& label, time_t time, bool store)
{
	auto e = std::make_shared<ChatEntry>();
	e->id = messageIdCounter++;
	e->kind = ChatEntry::STATUS;
	e->time = time;
	e->text = text;
	e->highlights = parseHighlights(text, std::string());
	e->severity = severity;
	e->statusType = type;
	e->label = label;
	return store ? add(e) : e;
}

std::vector<ChatEntryPtr> ChatCache::getLast(size_t count) const {
	std::lock_guard<std::mutex> l(mutex);
	const size_t n = std::min(count, messages.size());
	return std::vector<ChatEntryPtr>(messages.end() - n, messages.end());
}

size_t ChatCache::size() const {
	std::lock_guard<std::mutex> l(mutex);
	return messages.size();
}

bool ChatCache::setRead() {
	bool changed = false;
	std::lock_guard<std::mutex> l(mutex);
	for(auto& m: messages) {
		if(!m->read.exchange(true)) {
			changed = true;
		}
	}
	return changed;
}

bool ChatCache::clear() {
	std::lock_guard<std::mutex> l(mutex);
	const bool had = !messages.empty();
	messages.clear();
	return had;
}

json ChatCache::serializeCounts() const {
	size_t total = 0, user = 0, bot = 0, mention = 0, status = 0, verbose = 0;
	{
		std::lock_guard<std::mutex> l(mutex);
		total = messages.size();
		for(const auto& m: messages) {
			if(m->read) {
				continue;
			}

			if(m->kind == ChatEntry::CHAT) {
				(m->fromUser ? user : bot)++;
				if(m->hasMention) {
					mention++;
				}
			} else {
				status++;
				if(m->severity == LogMessage::SEV_VERBOSE) {
					verbose++;
				}
			}
		}
	}

	return {
		{ "total", total },
		{ "unread", {
			{ "user", user },
			{ "bot", bot },
			{ "mention", mention },
			{ "status", status },
			{ "verbose", verbose }
		} }
	};
}

json ChatCache::findHighlight(uint32_t id) const {
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& m: messages) {
		for(const auto& h: m->highlights) {
			if(h.id == id) {
				return serializeHighlight(h);
			}
		}
	}
	return json();
}

json ChatCache::serializeHighlight(const ChatHighlight& h) {
	const char* type = "bold";
	switch(h.type) {
	case ChatHighlight::LINK_URL: type = "link_url"; break;
	case ChatHighlight::LINK_TEXT: type = "link_text"; break;
	case ChatHighlight::USER: type = "user"; break;
	case ChatHighlight::BOLD: type = "bold"; break;
	}

	return {
		{ "id", h.id },
		{ "text", h.text },
		{ "position", { { "start", h.start }, { "end", h.end } } },
		{ "type", type },
		{ "tag", h.tag },
		{ "dupe", nullptr },
		{ "content_type", nullptr }
	};
}

json ChatCache::serialize(const ChatEntry& e) {
	json highlights = json::array();
	for(const auto& h: e.highlights) {
		highlights.push_back(serializeHighlight(h));
	}

	json ret = {
		{ "id", e.id },
		{ "text", e.text },
		{ "time", e.time },
		{ "is_read", e.read.load() },
		{ "highlights", highlights }
	};

	if(e.kind == ChatEntry::CHAT) {
		ret["from"] = e.from;
		ret["third_person"] = e.thirdPerson;
		ret["has_mention"] = e.hasMention;
		if(!e.to.is_null()) ret["to"] = e.to;
		if(!e.replyTo.is_null()) ret["reply_to"] = e.replyTo;
	} else {
		ret["severity"] = EventApi::severityToString(e.severity);
		ret["label"] = e.label;
		ret["type"] = e.statusType;
	}

	return ret;
}

json ChatCache::serializeListed(const ChatEntry& e) {
	return { { e.kind == ChatEntry::CHAT ? "chat_message" : "log_message", serialize(e) } };
}

}
}
