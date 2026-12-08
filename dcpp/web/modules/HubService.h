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

#ifndef DCPLUSPLUS_DCPP_WEB_HUB_SERVICE_H
#define DCPLUSPLUS_DCPP_WEB_HUB_SERVICE_H

#include <dcpp/core/Speaker.h>
#include <dcpp/forward.h>
#include <dcpp/hub/ClientListener.h>
#include <dcpp/hub/ClientManagerListener.h>
#include <dcpp/message/ChatMessage.h>
#include <dcpp/web/api/OrderedTasks.h>
#include <dcpp/web/modules/ChatCache.h>
#include <dcpp/web/modules/HubUser.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

class WebServerManager;

/** What the API knows about one hub: its state, users and chat. Updated by the hub's callbacks, read by requests. */
class HubEntry {
public:
	typedef std::shared_ptr<HubEntry> Ptr;

	enum ConnectState {
		STATE_CONNECTING,
		STATE_REDIRECT,
		STATE_PASSWORD,
		STATE_CONNECTED,
		STATE_DISCONNECTED
	};

	struct Snapshot {
		ConnectState state = STATE_DISCONNECTED;
		/** For STATE_REDIRECT: where the hub sent us. */
		std::string redirectUrl;
		std::string name;
		std::string description;
		std::string myNick;
		bool secure = false;
		bool trusted = false;
		std::string tlsInfo;
		/** The hub's certificate didn't have the keyprint that was asked for. */
		bool keyprintMismatch = false;
		/** The features the hub announced. */
		std::vector<std::string> supports;
		bool showJoins = false;
		bool favShowJoins = false;
		bool mainChatNotify = false;
	};

	struct Counts {
		int64_t shareSize = 0;
		size_t userCount = 0;
	};

	HubEntry(uint32_t id, const std::string& url, bool webOwned);

	/** The hub's id in the API (the client's unique id). */
	uint32_t getId() const noexcept { return id; }
	uint32_t getToken() const noexcept { return id; }
	const std::string& getUrl() const noexcept { return url; }
	/** Whether the API opened the hub (and so may close it); a hub a window owns is only read and chatted in. */
	bool isWebOwned() const noexcept { return webOwned; }

	const std::shared_ptr<HubLabel>& getLabel() const noexcept { return label; }
	ChatCache& getChat() noexcept { return chat; }
	/** Where the messages that come in are handled while a hook is asked about them (see HubService::deliverIncoming). */
	const std::shared_ptr<OrderedTasks>& getIncomingTasks() const noexcept { return incoming; }

	Snapshot getSnapshot() const;
	Counts getCounts() const;

	HubUserList getUsers() const;
	HubUserPtr findUser(uint32_t token) const;
	HubUserPtr findUserByCid(const std::string& cid) const;

	/** The state as the API words it: { id, str, data? }. */
	json serializeConnectState() const;
	static std::string stateToString(ConnectState state);

private:
	friend class HubService;

	const uint32_t id;
	const std::string url;
	const bool webOwned;
	const std::shared_ptr<HubLabel> label;
	ChatCache chat;
	std::shared_ptr<OrderedTasks> incoming;

	mutable std::mutex mutex;
	Snapshot snapshot;
	// By CID: unique in a hub (the hub session id is not: NMDC hubs have none).
	std::map<std::string, HubUserPtr> users;
};

class HubServiceListener {
public:
	virtual ~HubServiceListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> HubCreated;
	typedef X<1> HubRemoved;
	/** The names of the fields of the hub (as the API has them) that changed. */
	typedef X<2> HubUpdated;
	typedef X<3> ChatMessageAdded;
	typedef X<4> StatusMessageAdded;
	typedef X<5> UserAdded;
	typedef X<6> UserUpdated;
	typedef X<7> UserRemoved;
	/** The whole user list is gone (the hub disconnected). */
	typedef X<8> UsersCleared;
	/** A private message came or went through the hub; for the private chats. */
	typedef X<9> PrivateMessage;
	/** A chat text starting with a slash was posted: the command (see chatCommandEvent), not sent to the hub. */
	typedef X<10> ChatCommand;

	virtual void on(HubCreated, const HubEntry::Ptr&) noexcept { }
	virtual void on(HubRemoved, const HubEntry::Ptr&) noexcept { }
	virtual void on(HubUpdated, const HubEntry::Ptr&, const std::set<std::string>&) noexcept { }
	virtual void on(ChatMessageAdded, const HubEntry::Ptr&, const ChatEntryPtr&) noexcept { }
	/** The last argument is the owner: when set, only the session with that owner id is to get the message. */
	virtual void on(StatusMessageAdded, const HubEntry::Ptr&, const ChatEntryPtr&, const std::string&) noexcept { }
	virtual void on(UserAdded, const HubEntry::Ptr&, const HubUserPtr&) noexcept { }
	virtual void on(UserUpdated, const HubEntry::Ptr&, const HubUserPtr&, const PropertyIdSet&) noexcept { }
	virtual void on(UserRemoved, const HubEntry::Ptr&, const HubUserPtr&) noexcept { }
	virtual void on(UsersCleared, const HubEntry::Ptr&) noexcept { }
	virtual void on(PrivateMessage, const HubEntry::Ptr&, const ChatMessage&) noexcept { }
	virtual void on(ChatCommand, const HubEntry::Ptr&, const json&) noexcept { }
};

/**
 * Follows the client's hubs for the web API, the way a hub window does: through the hubs' own events.
 * Hubs opened through the API are owned by the API (it connects them, handles passwords and redirects, and
 * closes them); hubs the windows opened are only read and chatted in.
 *
 * Actions that change a hub (connect, close, send) must run where the windows run theirs; see
 * WebServerManager::runOnCore. The functions here that say so expect to be called there.
 */
class HubService : public Speaker<HubServiceListener>, private ClientManagerListener, private ClientListener {
public:
	explicit HubService(WebServerManager* server);

	/**
	 * Hand over a message that came in: it is shown (and told to the clients) once the clients that take
	 * part in the incoming-message hook have had their say. With no hook it is done at once; with one it is
	 * done in order on a worker, so a slow client doesn't keep the hub waiting. Messages of private chats
	 * that came through the hub are handled with the hub's.
	 * @param hookId the hook to ask
	 * @param done what is done with the message when it was not rejected
	 */
	void deliverIncoming(const HubEntry::Ptr& hub, const ChatEntryPtr& message, const std::string& hookId,
		std::function<void ()> done);
	~HubService();

	/** Start following the hubs (the ones that exist now and the ones that come). */
	void start();
	void stop();

	std::vector<HubEntry::Ptr> getHubs() const;
	HubEntry::Ptr find(uint32_t id) const;
	HubEntry::Ptr findByUrl(const std::string& url) const;

	// ---- Actions, on the core thread ----

	/** Open a hub for the API and connect it. @throws std::runtime_error when the address is no good */
	HubEntry::Ptr connect(const std::string& url);
	/** Close a hub the API opened. False when there is no such hub or the API didn't open it. */
	bool close(uint32_t id);
	bool reconnect(uint32_t id);
	bool sendPassword(uint32_t id, const std::string& password);
	/** Send a chat message to the hub. @throws std::runtime_error with the reason when it can't be sent */
	void sendMessage(uint32_t id, const std::string& text, bool thirdPerson);
	/** Change the hub's settings; what isn't set stays. A new nick is used at the next connect. */
	struct SettingsUpdate {
		std::optional<std::string> nick;
		std::optional<bool> showJoins;
		std::optional<bool> favShowJoins;
		std::optional<bool> mainChatNotify;
	};
	/** False when there is no such hub. */
	bool applySettings(uint32_t id, const SettingsUpdate& update);
	/** Follow a redirect the hub sent: open the new address and close the old hub. Returns the new hub. */
	HubEntry::Ptr followRedirect(uint32_t id);

	/** Write a line in the hub's chat (not sent to the hub). */
	/** @param owner for a message to one session only (not kept in the chat): its owner id (see chatOwnerId) */
	/** The hubs with one of the addresses (canonical forms, Util::hubUrlKey) got in or out of the favorites: tell the sessions. */
	void favoriteChanged(const std::vector<std::string>& keys);
	/** Tell the sessions that listen about a command typed in the hub's chat. */
	void postCommand(const HubEntry::Ptr& hub, const json& command) { fire(HubServiceListener::ChatCommand(), hub, command); }
	ChatEntryPtr addStatus(const HubEntry::Ptr& hub, const std::string& text, LogMessage::Severity severity, const std::string& type, const std::string& label,
		const std::string& owner = std::string());

	/** Send a private message to a user of the hub. @throws std::runtime_error with the reason */
	void sendPrivateMessage(const std::string& cid, const std::string& hubUrl, const std::string& text, bool thirdPerson);

	/** A user as a chat message shows it: the hub's entry for them, or a bare one when they aren't in the list. */
	static json serializeUserForChat(const HubEntry::Ptr& hub, const UserPtr& user, const std::string& fallbackNick);
	/** The text of a chat message without the "<nick> " (or "* nick ") the core puts in front of it. */
	static std::string messageBody(const ChatMessage& message);

private:
	// ClientManagerListener
	void on(ClientManagerListener::ClientCreated, Client* c) noexcept override;
	void on(ClientManagerListener::ClientRemoved, Client* c) noexcept override;

	// ClientListener
	void on(ClientListener::Connecting, Client* c) noexcept override;
	void on(ClientListener::Connected, Client* c) noexcept override;
	void on(ClientListener::UserUpdated, Client* c, const OnlineUser& user) noexcept override;
	void on(ClientListener::UsersUpdated, Client* c, const OnlineUserList& users) noexcept override;
	void on(ClientListener::UserRemoved, Client* c, const OnlineUser& user) noexcept override;
	void on(ClientListener::Redirect, Client* c, const std::string& url) noexcept override;
	void on(ClientListener::Failed, Client* c, const std::string& reason) noexcept override;
	void on(ClientListener::GetPassword, Client* c) noexcept override;
	void on(ClientListener::HubUpdated, Client* c) noexcept override;
	void on(ClientListener::Message, Client* c, const ChatMessage& message) noexcept override;
	void completeIncoming(const HubEntry::Ptr& hub, const ChatEntryPtr& message);
	void on(ClientListener::StatusMessage, Client* c, const std::string& message, int flags) noexcept override;
	void on(ClientListener::HubFull, Client* c) noexcept override;
	void on(ClientListener::NickTaken, Client* c) noexcept override;

	HubEntry::Ptr add(Client* c, bool webOwned);
	HubEntry::Ptr findForClient(Client* c) const;
	/** The client with the id, or null; only valid on the core thread. */
	static Client* findClient(uint32_t id);

	/** Read the state from the client; returns the names of the API fields that changed. */
	std::set<std::string> readSnapshot(const HubEntry::Ptr& hub, Client* c, bool* stateChanged = nullptr);
	void setState(const HubEntry::Ptr& hub, HubEntry::ConnectState state, const std::string& redirectUrl = std::string());
	void clearUsers(const HubEntry::Ptr& hub);
	void upsertUser(const HubEntry::Ptr& hub, const OnlineUser& user);
	ChatEntryPtr status(const HubEntry::Ptr& hub, const std::string& text, LogMessage::Severity severity, const std::string& type, const std::string& label,
		const std::string& owner = std::string());
	WebServerManager* const server;
	std::atomic<bool> running { false };

	mutable std::mutex mutex;
	std::map<uint32_t, HubEntry::Ptr> hubs;
};

}
}

#endif
