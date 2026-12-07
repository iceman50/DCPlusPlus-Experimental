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

#ifndef DCPLUSPLUS_DCPP_WEB_PRIVATE_CHAT_SERVICE_H
#define DCPLUSPLUS_DCPP_WEB_PRIVATE_CHAT_SERVICE_H

#include <dcpp/core/Speaker.h>
#include <dcpp/user/User.h>
#include <dcpp/web/modules/HubService.h>

#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

/** One conversation with one user, for the API. */
class PrivateChatEntry {
public:
	typedef std::shared_ptr<PrivateChatEntry> Ptr;

	PrivateChatEntry(const UserPtr& user, const std::string& hubUrl);

	const UserPtr& getUser() const noexcept { return user; }
	/** The id in the API: the user's CID. */
	const std::string& getId() const noexcept { return id; }
	std::string getHubUrl() const;
	void setHubUrl(const std::string& url);
	ChatCache& getChat() noexcept { return chat; }

private:
	const UserPtr user;
	const std::string id;
	ChatCache chat;
	mutable std::mutex mutex;
	std::string hubUrl;
};

class PrivateChatServiceListener {
public:
	virtual ~PrivateChatServiceListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> ChatCreated;
	typedef X<1> ChatRemoved;
	/** The names of the fields of the chat (as the API has them) that changed. */
	typedef X<2> ChatUpdated;
	typedef X<3> ChatMessageAdded;
	typedef X<4> StatusMessageAdded;
	/** A chat text starting with a slash was posted: the command (see chatCommandEvent), not sent. */
	typedef X<5> ChatCommand;

	virtual void on(ChatCreated, const PrivateChatEntry::Ptr&) noexcept { }
	virtual void on(ChatRemoved, const PrivateChatEntry::Ptr&) noexcept { }
	virtual void on(ChatUpdated, const PrivateChatEntry::Ptr&, const std::set<std::string>&) noexcept { }
	virtual void on(ChatMessageAdded, const PrivateChatEntry::Ptr&, const ChatEntryPtr&) noexcept { }
	/** The last argument is the owner: when set, only the session with that owner id is to get the message. */
	virtual void on(StatusMessageAdded, const PrivateChatEntry::Ptr&, const ChatEntryPtr&, const std::string&) noexcept { }
	virtual void on(ChatCommand, const PrivateChatEntry::Ptr&, const json&) noexcept { }
};

/**
 * The private chats of the web API. A chat starts when somebody sends a private message, or when the API opens
 * one; it stays until the API closes it. (A client window that shows the same conversation is separate: both see
 * the messages.) Messages that come over a direct (CCPM) connection are not followed.
 */
class PrivateChatService : public Speaker<PrivateChatServiceListener>, private HubServiceListener {
public:
	/** The most chats kept; messages from further users are dropped until the API closes some. */
	static constexpr size_t maxChats = 500;

	PrivateChatService(WebServerManager* server);
	~PrivateChatService();

	void start();
	void stop();

	std::vector<PrivateChatEntry::Ptr> getChats() const;
	PrivateChatEntry::Ptr find(const std::string& cid) const;

	/** Open a chat with the user; null when there is one already. */
	PrivateChatEntry::Ptr open(const UserPtr& user, const std::string& hubUrl, bool* created = nullptr);
	bool close(const std::string& cid);
	/** Change the hub the messages go through. */
	bool setHubUrl(const std::string& cid, const std::string& hubUrl);

	/** Send a message to the user of the chat, on the core thread. @throws std::runtime_error with the reason */
	void sendMessage(const std::string& cid, const std::string& text, bool thirdPerson);
	void postCommand(const PrivateChatEntry::Ptr& chat, const json& command) { fire(PrivateChatServiceListener::ChatCommand(), chat, command); }
	/** @param owner for a message to one session only (not kept in the chat): its owner id (see chatOwnerId) */
	ChatEntryPtr addStatus(const PrivateChatEntry::Ptr& chat, const std::string& text, LogMessage::Severity severity,
		const std::string& type, const std::string& label, const std::string& owner = std::string());

private:
	void on(HubServiceListener::PrivateMessage, const HubEntry::Ptr& hub, const ChatMessage& message) noexcept override;
	void on(HubServiceListener::UserAdded, const HubEntry::Ptr& hub, const HubUserPtr& user) noexcept override;
	void on(HubServiceListener::UserRemoved, const HubEntry::Ptr& hub, const HubUserPtr& user) noexcept override;

	void userChanged(const std::string& cid);

	WebServerManager* const server;
	std::atomic<bool> running { false };

	mutable std::mutex mutex;
	std::map<std::string, PrivateChatEntry::Ptr> chats;
};

}
}

#endif
