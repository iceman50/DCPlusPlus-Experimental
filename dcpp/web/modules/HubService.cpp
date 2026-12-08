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
#include <dcpp/web/modules/HubService.h>

#include <dcpp/hub/Client.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/settings/HubSettings.h>
#include <dcpp/user/HintedUser.h>
#include <dcpp/user/OnlineUser.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/WebServerSettings.h>

#include <algorithm>
#include <set>
#include <stdexcept>

namespace dcpp {
namespace web {

namespace {

const std::string INCOMING_HUB_MESSAGE_HOOK = "hub_incoming_message_hook";

// Set while the API itself creates a client, so the creation event (which comes on the same thread) can tell.
thread_local bool creatingForApi = false;

struct ApiCreationScope {
	ApiCreationScope() { creatingForApi = true; }
	~ApiCreationScope() { creatingForApi = false; }
};

}

// ---- HubEntry ------------------------------------------------------------------------------------

HubEntry::HubEntry(uint32_t id, const std::string& url, bool webOwned) :
	id(id), url(url), webOwned(webOwned), label(std::make_shared<HubLabel>(id, url)) { }

HubEntry::Snapshot HubEntry::getSnapshot() const {
	std::lock_guard<std::mutex> l(mutex);
	return snapshot;
}

HubEntry::Counts HubEntry::getCounts() const {
	Counts c;
	std::lock_guard<std::mutex> l(mutex);
	c.userCount = users.size();
	for(const auto& u: users) {
		c.shareSize += u.second->getData()->shareSize;
	}
	return c;
}

HubUserList HubEntry::getUsers() const {
	HubUserList ret;
	std::lock_guard<std::mutex> l(mutex);
	ret.reserve(users.size());
	for(const auto& u: users) {
		ret.push_back(u.second);
	}
	return ret;
}

HubUserPtr HubEntry::findUser(uint32_t token) const {
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& u: users) {
		if(u.second->getToken() == token) {
			return u.second;
		}
	}
	return nullptr;
}

HubUserPtr HubEntry::findUserByCid(const std::string& cid) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = users.find(cid);
	return i == users.end() ? nullptr : i->second;
}

std::string HubEntry::stateToString(ConnectState state) {
	switch(state) {
	case STATE_CONNECTING: return "connecting";
	case STATE_REDIRECT: return "redirect";
	case STATE_PASSWORD: return "password";
	case STATE_CONNECTED: return "connected";
	default: return "disconnected";
	}
}

json HubEntry::serializeConnectState() const {
	const auto s = getSnapshot();

	std::string text;
	switch(s.state) {
	case STATE_CONNECTING: text = "Connecting"; break;
	case STATE_REDIRECT: text = "Redirect requested"; break;
	case STATE_PASSWORD: text = "Password required"; break;
	case STATE_CONNECTED: text = "Connected"; break;
	default: text = "Disconnected"; break;
	}

	json ret = {
		{ "id", stateToString(s.state) },
		{ "str", text }
	};
	if(s.state == STATE_DISCONNECTED && s.keyprintMismatch) {
		ret = { { "id", "keyprint_mismatch" }, { "str", "Keyprint mismatch" } };
	}

	if(s.state == STATE_REDIRECT) {
		ret["data"] = { { "hub_url", s.redirectUrl } };
	}
	return ret;
}

// ---- HubService ----------------------------------------------------------------------------------

HubService::HubService(WebServerManager* server) : server(server) { }

HubService::~HubService() {
	stop();
}

void HubService::start() {
	auto cm = ClientManager::getInstance();
	if(!cm || running.exchange(true)) {
		return;
	}

	cm->addListener(this);

	// The hubs the windows have open now.
	auto lock = cm->lock();
	for(auto c: cm->getClients()) {
		add(c, false);
		// The hub tells everyone about its users again, which fills our list.
		c->updateUsers();
	}
}

void HubService::stop() {
	if(!running.exchange(false)) {
		return;
	}

	auto cm = ClientManager::getInstance();
	std::map<uint32_t, HubEntry::Ptr> old;
	{
		std::lock_guard<std::mutex> l(mutex);
		old.swap(hubs);
	}

	if(cm) {
		cm->removeListener(this);

		auto lock = cm->lock();
		for(auto c: cm->getClients()) {
			if(old.find(c->getUniqueId()) != old.end()) {
				c->removeListener(this);
			}
		}
	}
}

std::vector<HubEntry::Ptr> HubService::getHubs() const {
	std::vector<HubEntry::Ptr> ret;
	std::lock_guard<std::mutex> l(mutex);
	ret.reserve(hubs.size());
	for(const auto& h: hubs) {
		ret.push_back(h.second);
	}
	return ret;
}

HubEntry::Ptr HubService::find(uint32_t id) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = hubs.find(id);
	return i == hubs.end() ? nullptr : i->second;
}

HubEntry::Ptr HubService::findByUrl(const std::string& url) const {
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& h: hubs) {
		if(Util::stricmp(h.second->getUrl(), url) == 0) {
			return h.second;
		}
	}
	return nullptr;
}

HubEntry::Ptr HubService::findForClient(Client* c) const {
	return find(c->getUniqueId());
}

Client* HubService::findClient(uint32_t id) {
	auto cm = ClientManager::getInstance();
	if(!cm) {
		return nullptr;
	}

	auto lock = cm->lock();
	for(auto c: cm->getClients()) {
		if(c->getUniqueId() == id) {
			return c;
		}
	}
	return nullptr;
}

HubEntry::Ptr HubService::add(Client* c, bool webOwned) {
	HubEntry::Ptr hub;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = hubs.find(c->getUniqueId());
		if(i != hubs.end()) {
			return i->second;
		}

		hub = std::make_shared<HubEntry>(c->getUniqueId(), c->getHubUrl(), webOwned);
		hub->incoming = std::make_shared<OrderedTasks>([server = server](std::function<void ()> f) {
			return server->addAsyncTask(std::move(f));
		}, 1000);
		hub->snapshot.state = c->isConnected() ? HubEntry::STATE_CONNECTED : HubEntry::STATE_DISCONNECTED;
		hubs.emplace(hub->getId(), hub);
	}

	readSnapshot(hub, c);
	c->addListener(this);
	fire(HubServiceListener::HubCreated(), hub);
	return hub;
}

std::set<std::string> HubService::readSnapshot(const HubEntry::Ptr& hub, Client* c, bool*) {
	std::set<std::string> changed;

	const std::string name = c->getHubName();
	const std::string description = c->getHubDescription();
	const std::string nick = c->get(HubSettings::Nick);
	const bool showJoins = static_cast<bool>(c->get(HubSettings::ShowJoins));
	const bool favShowJoins = static_cast<bool>(c->get(HubSettings::FavShowJoins));

	bool secure = false, trusted = false;
	std::string tlsInfo;
	if(c->isConnected()) {
		secure = c->isSecure();
		trusted = secure && c->isTrusted();
		if(secure) {
			tlsInfo = c->getTlsInfo();
		}
	}

	const std::string myNick = c->getMyNick();
	const auto supports = c->getHubSupports();

	{
		std::lock_guard<std::mutex> l(hub->mutex);
		auto& s = hub->snapshot;
		if(s.name != name || s.description != description || s.supports != supports) {
			changed.insert("identity");
		}
		if(s.secure != secure || s.trusted != trusted || s.tlsInfo != tlsInfo) {
			changed.insert("encryption");
		}
		if(s.showJoins != showJoins || s.favShowJoins != favShowJoins || s.myNick != nick) {
			changed.insert("settings");
		}

		s.name = name;
		s.description = description;
		s.secure = secure;
		s.trusted = trusted;
		s.tlsInfo = tlsInfo;
		s.supports = supports;
		s.showJoins = showJoins;
		s.favShowJoins = favShowJoins;
		// The nick that is used in the hub, once known; the setting before that.
		s.myNick = myNick.empty() ? nick : myNick;
	}

	hub->label->setName(name);
	return changed;
}

void HubService::setState(const HubEntry::Ptr& hub, HubEntry::ConnectState state, const std::string& redirectUrl) {
	{
		std::lock_guard<std::mutex> l(hub->mutex);
		if(hub->snapshot.state == state && hub->snapshot.redirectUrl == redirectUrl) {
			return;
		}

		hub->snapshot.state = state;
		hub->snapshot.redirectUrl = redirectUrl;
	}

	fire(HubServiceListener::HubUpdated(), hub, std::set<std::string>{ "connect_state" });
}

void HubService::clearUsers(const HubEntry::Ptr& hub) {
	{
		std::lock_guard<std::mutex> l(hub->mutex);
		if(hub->users.empty()) {
			return;
		}
		hub->users.clear();
	}

	fire(HubServiceListener::UsersCleared(), hub);
}

void HubService::upsertUser(const HubEntry::Ptr& hub, const OnlineUser& user) {
	const auto cid = user.getUser()->getCID().toBase32();

	HubUserPtr existing;
	bool wasWaiting = false;
	{
		std::lock_guard<std::mutex> l(hub->mutex);
		auto i = hub->users.find(cid);
		if(i != hub->users.end()) {
			existing = i->second;
		}
		wasWaiting = hub->snapshot.state == HubEntry::STATE_PASSWORD || hub->snapshot.state == HubEntry::STATE_CONNECTING;
	}

	if(existing) {
		auto changed = existing->update(user);
		if(!changed.empty()) {
			fire(HubServiceListener::UserUpdated(), hub, existing, changed);
		}
	} else {
		auto created = std::make_shared<HubUser>(user, hub->label);
		{
			std::lock_guard<std::mutex> l(hub->mutex);
			hub->users[cid] = created;
		}
		fire(HubServiceListener::UserAdded(), hub, created);
	}

	// Users arriving means the login went through.
	if(wasWaiting) {
		setState(hub, HubEntry::STATE_CONNECTED);
	}
}

ChatEntryPtr HubService::status(const HubEntry::Ptr& hub, const std::string& text, LogMessage::Severity severity,
	const std::string& type, const std::string& label, const std::string& owner)
{
	auto e = hub->chat.addStatus(text, severity, type, label, time(nullptr), owner.empty());
	fire(HubServiceListener::StatusMessageAdded(), hub, e, owner);
	return e;
}

void HubService::favoriteChanged(const std::vector<std::string>& keys) {
	for(const auto& hub: getHubs()) {
		if(std::find(keys.begin(), keys.end(), Util::hubUrlKey(hub->getUrl())) != keys.end()) {
			fire(HubServiceListener::HubUpdated(), hub, std::set<std::string>{ "favorite_hub" });
		}
	}
}

ChatEntryPtr HubService::addStatus(const HubEntry::Ptr& hub, const std::string& text, LogMessage::Severity severity,
	const std::string& type, const std::string& label, const std::string& owner)
{
	return status(hub, text, severity, type, label, owner);
}

std::string HubService::messageBody(const ChatMessage& m) {
	const auto name = Text::toDisplayName(m.nick);
	const auto prefix = m.thirdPerson ? "* " + name + " " : "<" + name + "> ";
	const auto pos = m.message.find(prefix);
	return pos == std::string::npos ? m.message : m.message.substr(pos + prefix.size());
}

json HubService::serializeUserForChat(const HubEntry::Ptr& hub, const UserPtr& user, const std::string& fallbackNick) {
	if(user) {
		if(auto u = hub->findUserByCid(user->getCID().toBase32())) {
			return u->serialize();
		}
	}

	// Somebody who isn't in the list (the hub's own messages, a user who has left).
	return {
		{ "id", 0 },
		{ "cid", user ? user->getCID().toBase32() : std::string() },
		{ "nick", fallbackNick },
		{ "share_size", 0 },
		{ "tag", "" },
		{ "upload_speed", 0 },
		{ "download_speed", 0 },
		{ "file_count", 0 },
		{ "upload_slots", 0 },
		{ "hub_session_id", hub->getId() },
		{ "hub_url", hub->getUrl() },
		{ "hub_name", hub->getLabel()->getName() },
		{ "supports", json::array() },
		{ "flags", json::array() }
	};
}

// ---- Core events ---------------------------------------------------------------------------------

void HubService::on(ClientManagerListener::ClientCreated, Client* c) noexcept {
	if(running) {
		add(c, creatingForApi);
	}
}

void HubService::on(ClientManagerListener::ClientRemoved, Client* c) noexcept {
	HubEntry::Ptr hub;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = hubs.find(c->getUniqueId());
		if(i == hubs.end()) {
			return;
		}

		hub = i->second;
		hubs.erase(i);
	}

	c->removeListener(this);
	fire(HubServiceListener::HubRemoved(), hub);
}

// ---- Hub events ----------------------------------------------------------------------------------

void HubService::on(ClientListener::Connecting, Client* c) noexcept {
	auto hub = findForClient(c);
	if(!hub) return;

	clearUsers(hub);
	readSnapshot(hub, c);
	setState(hub, HubEntry::STATE_CONNECTING);
	status(hub, "Connecting to " + c->getHubUrl() + "...", LogMessage::SEV_INFO, "server", std::string());
}

void HubService::on(ClientListener::Connected, Client* c) noexcept {
	auto hub = findForClient(c);
	if(!hub) return;

	auto changed = readSnapshot(hub, c);
	setState(hub, HubEntry::STATE_CONNECTED);
	if(!changed.empty()) {
		fire(HubServiceListener::HubUpdated(), hub, changed);
	}

	{
		const auto snapshot = hub->getSnapshot();
		HistoryStore::Recent recent;
		recent.name = snapshot.name.empty() ? hub->getUrl() : snapshot.name;
		recent.description = snapshot.description;
		recent.hubUrl = hub->getUrl();
		recent.lastOpened = GET_TIME();
		server->getHistory().addRecent(HistoryStore::RECENT_HUB, recent);
	}
	status(hub, "Connected", LogMessage::SEV_INFO, "server", std::string());
}

void HubService::on(ClientListener::UserUpdated, Client* c, const OnlineUser& user) noexcept {
	auto hub = findForClient(c);
	if(!hub) return;

	upsertUser(hub, user);
}

void HubService::on(ClientListener::UsersUpdated, Client* c, const OnlineUserList& users) noexcept {
	auto hub = findForClient(c);
	if(!hub) return;

	for(auto u: users) {
		upsertUser(hub, *u);
	}
}

void HubService::on(ClientListener::UserRemoved, Client* c, const OnlineUser& user) noexcept {
	auto hub = findForClient(c);
	if(!hub) return;

	HubUserPtr removed;
	{
		std::lock_guard<std::mutex> l(hub->mutex);
		auto i = hub->users.find(user.getUser()->getCID().toBase32());
		if(i == hub->users.end()) {
			return;
		}

		removed = i->second;
		hub->users.erase(i);
	}

	fire(HubServiceListener::UserRemoved(), hub, removed);
}

void HubService::on(ClientListener::Redirect, Client* c, const std::string& url) noexcept {
	auto hub = findForClient(c);
	if(!hub) return;

	setState(hub, HubEntry::STATE_REDIRECT, url);
	status(hub, "The hub asked to redirect to " + url, LogMessage::SEV_INFO, "server", std::string());
}

void HubService::on(ClientListener::Failed, Client* c, const std::string& reason) noexcept {
	auto hub = findForClient(c);
	if(!hub) return;

	clearUsers(hub);

	// A redirect ends the connection too; keep showing it as one.
	bool redirecting;
	{
		std::lock_guard<std::mutex> l(hub->mutex);
		redirecting = hub->snapshot.state == HubEntry::STATE_REDIRECT;
		hub->snapshot.keyprintMismatch = c->isKeyprintMismatch();
	}
	if(!redirecting) {
		setState(hub, HubEntry::STATE_DISCONNECTED);
	}

	status(hub, reason, LogMessage::SEV_ERROR, "server", std::string());
}

void HubService::on(ClientListener::GetPassword, Client* c) noexcept {
	auto hub = findForClient(c);
	if(!hub) return;

	if(hub->isWebOwned() && !c->getPassword().empty()) {
		// The stored password, as a hub window sends it.
		const auto id = hub->getId();
		server->runOnCore([id] {
			if(auto client = findClient(id)) {
				client->password(client->getPassword());
			}
		});
		status(hub, "Stored password sent", LogMessage::SEV_INFO, "server", std::string());
		return;
	}

	setState(hub, HubEntry::STATE_PASSWORD);
	status(hub, "A password is required", LogMessage::SEV_INFO, "server", std::string());
}

void HubService::on(ClientListener::HubUpdated, Client* c) noexcept {
	auto hub = findForClient(c);
	if(!hub) return;

	auto changed = readSnapshot(hub, c);
	if(!changed.empty()) {
		fire(HubServiceListener::HubUpdated(), hub, changed);
	}
}

void HubService::on(ClientListener::Message, Client* c, const ChatMessage& message) noexcept {
	auto hub = findForClient(c);
	if(!hub) return;

	if(message.to && message.replyTo) {
		fire(HubServiceListener::PrivateMessage(), hub, message);
		return;
	}

	const bool fromSelf = message.from && message.from == c->getMyIdentity().getUser();

	bool fromUser = true;
	if(message.from) {
		if(auto u = hub->findUserByCid(message.from->getCID().toBase32())) {
			auto d = u->getData();
			if(d->ignored) {
				return;
			}
			fromUser = !d->bot && !d->hub;
		}
	}

	const auto from = serializeUserForChat(hub, message.from, message.nick);
	const auto myNick = hub->getSnapshot().myNick;
	auto e = ChatCache::makeChat(messageBody(message), from, json(), json(), message.thirdPerson, fromUser,
		message.timestamp, fromSelf ? std::string() : myNick, fromSelf);
	deliverIncoming(hub, e, INCOMING_HUB_MESSAGE_HOOK, [this, hub, e] { completeIncoming(hub, e); });
}

void HubService::completeIncoming(const HubEntry::Ptr& hub, const ChatEntryPtr& message) {
	hub->chat.add(message);
	fire(HubServiceListener::ChatMessageAdded(), hub, message);
}

void HubService::deliverIncoming(const HubEntry::Ptr& hub, const ChatEntryPtr& message, const std::string& hookId,
	std::function<void ()> done)
{
	// What the hook is asked, then what is done: in order, and not on the thread that reported the message.
	const auto handle = [this, hookId, message, done = std::move(done)] {
		const int timeout = static_cast<int>(server->getSettings().get(WebServerSettings::INCOMING_CHAT_MESSAGE_HOOK_TIMEOUT).num());
		if(ChatCache::applyIncomingHook(server->getHooks(), hookId, timeout, *message)) {
			done();
		}
	};

	const auto& tasks = hub->getIncomingTasks();
	const bool hooked = server->getHooks().hasSubscribers(hookId);
	// Keeping the order: while earlier messages wait for a hook, the ones after them wait too.
	if(tasks && (hooked || !tasks->idle()) && tasks->post(handle)) {
		return;
	}

	handle();
}

void HubService::on(ClientListener::StatusMessage, Client* c, const std::string& message, int flags) noexcept {
	auto hub = findForClient(c);
	if(!hub) return;

	status(hub, message, LogMessage::SEV_INFO, (flags & ClientListener::FLAG_IS_SPAM) ? "spam" : "server", std::string());
}

void HubService::on(ClientListener::HubFull, Client* c) noexcept {
	if(auto hub = findForClient(c)) {
		status(hub, "The hub is full", LogMessage::SEV_ERROR, "server", std::string());
	}
}

void HubService::on(ClientListener::NickTaken, Client* c) noexcept {
	if(auto hub = findForClient(c)) {
		status(hub, "The nick is already taken", LogMessage::SEV_ERROR, "server", std::string());
	}
}

// ---- Actions -------------------------------------------------------------------------------------

HubEntry::Ptr HubService::connect(const std::string& url) {
	auto cm = ClientManager::getInstance();
	if(!cm) {
		throw std::runtime_error("The client isn't ready");
	}

	Client* c;
	{
		ApiCreationScope scope;
		c = cm->getClient(url);
	}

	auto hub = findForClient(c);
	if(!hub) {
		// The service isn't following hubs (stopping): don't leave a hub nobody can see.
		cm->putClient(c);
		throw std::runtime_error("The web server is stopping");
	}

	c->connect();
	return hub;
}

bool HubService::close(uint32_t id) {
	auto hub = find(id);
	auto c = findClient(id);
	if(!hub || !c || !hub->isWebOwned()) {
		return false;
	}

	c->disconnect(false);
	ClientManager::getInstance()->putClient(c);
	return true;
}

bool HubService::reconnect(uint32_t id) {
	auto c = findClient(id);
	if(!c) {
		return false;
	}

	c->reconnect();
	return true;
}

bool HubService::sendPassword(uint32_t id, const std::string& password) {
	auto c = findClient(id);
	if(!c) {
		return false;
	}

	c->setPassword(password);
	c->password(password);
	return true;
}

void HubService::sendMessage(uint32_t id, const std::string& text, bool thirdPerson) {
	auto c = findClient(id);
	if(!c) {
		throw std::runtime_error("The hub was not found");
	}

	if(!c->isConnected()) {
		throw std::runtime_error("The hub is not connected");
	}

	if(!c->hubMessage(text, thirdPerson)) {
		throw std::runtime_error("The message could not be sent");
	}
}

bool HubService::applySettings(uint32_t id, const SettingsUpdate& update) {
	auto hub = find(id);
	auto c = findClient(id);
	if(!hub || !c) {
		return false;
	}

	if(update.nick) {
		c->get(HubSettings::Nick) = *update.nick;
	}
	if(update.showJoins) {
		c->get(HubSettings::ShowJoins) = *update.showJoins;
	}
	if(update.favShowJoins) {
		c->get(HubSettings::FavShowJoins) = *update.favShowJoins;
	}
	if(update.mainChatNotify) {
		std::lock_guard<std::mutex> l(hub->mutex);
		hub->snapshot.mainChatNotify = *update.mainChatNotify;
	}

	auto changed = readSnapshot(hub, c);
	if(update.mainChatNotify) {
		changed.insert("settings");
	}
	if(!changed.empty()) {
		fire(HubServiceListener::HubUpdated(), hub, changed);
	}
	return true;
}

HubEntry::Ptr HubService::followRedirect(uint32_t id) {
	auto hub = find(id);
	if(!hub) {
		throw std::runtime_error("The hub was not found");
	}

	if(!hub->isWebOwned()) {
		throw std::runtime_error("The hub is open in a window of the client; follow the redirect there");
	}

	const auto s = hub->getSnapshot();
	if(s.state != HubEntry::STATE_REDIRECT || s.redirectUrl.empty()) {
		throw std::runtime_error("The hub has not asked for a redirect");
	}

	// As the client's windows do: no second connection to a hub that is open already.
	const auto open = findByUrl(s.redirectUrl);
	if(open && open->getId() != id) {
		throw std::runtime_error("The hub to redirect to is open already");
	}

	auto fresh = connect(s.redirectUrl);
	close(id);
	return fresh;
}

void HubService::sendPrivateMessage(const std::string& cid, const std::string& hubUrl, const std::string& text, bool thirdPerson) {
	auto cm = ClientManager::getInstance();
	if(!cm) {
		throw std::runtime_error("The client isn't ready");
	}

	const CID userCid(cid);
	auto user = cm->findUser(userCid);
	if(!user || !user->isOnline()) {
		throw std::runtime_error("The user is offline");
	}

	if(!cm->privateMessage(HintedUser(user, hubUrl), text, thirdPerson, true, false)) {
		throw std::runtime_error("The message could not be sent");
	}
}

}
}
