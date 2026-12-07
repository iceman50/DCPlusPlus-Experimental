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
#include <dcpp/web/modules/HubApi.h>

#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/EventApi.h>
#include <dcpp/web/modules/FavoriteHubApi.h>
#include <dcpp/web/modules/ShareProfileApi.h>

#include <dcpp/util/Util.h>

#include <algorithm>
#include <cstring>
#include <set>

namespace dcpp {
namespace web {

namespace {

typedef ApiModule::Param Param;

/** Problems the caller can fix are bad requests, not server errors. */
template<class F>
json badRequestOnError(F f) {
	try {
		return f();
	} catch(const RequestException&) {
		throw;
	} catch(const JsonException&) {
		throw;
	} catch(const std::runtime_error& e) {
		throw RequestException(status::bad_request, e.what());
	}
}

const std::vector<std::string> statusTypes = { "system", "private", "server", "spam", "history" };

bool hasHubScheme(const std::string& url) {
	static const char* const schemes[] = { "adc://", "adcs://", "dchub://", "nmdcs://" };
	for(auto s: schemes) {
		if(Util::strnicmp(url.c_str(), s, strlen(s)) == 0 && url.size() > strlen(s)) {
			return true;
		}
	}
	return false;
}

/** The hubs a request names by address; all the hubs that are up when it names none. */
std::vector<HubEntry::Ptr> hubsFromUrls(HubService& service, const json& body, bool onlyConnected) {
	const auto urls = JsonUtil::getOptionalFieldDefault<std::vector<std::string>>("hub_urls", body, std::vector<std::string>());

	std::vector<HubEntry::Ptr> ret;
	if(urls.empty()) {
		for(auto& h: service.getHubs()) {
			if(!onlyConnected || h->getSnapshot().state == HubEntry::STATE_CONNECTED) {
				ret.push_back(h);
			}
		}
	} else {
		for(const auto& u: urls) {
			if(auto h = service.findByUrl(u)) {
				ret.push_back(h);
			}
		}
	}
	return ret;
}

}

// ---- HubSessionApi -------------------------------------------------------------------------------

HubSessionApi::HubSessionApi(HubApi* parent, const HubEntry::Ptr& hub) :
	EntityModule(parent, hub->getId()), hub(hub),
	userView("hub_user_view", this, HubUserUtils::propertyHandler, [hub] { return hub->getUsers(); }, 500)
{
	createSubscriptions({ "hub_updated", "hub_counts_updated", "hub_message", "hub_status", "hub_text_command",
		"hub_user_connected", "hub_user_updated", "hub_user_disconnected" });

	handler(Access::HUBS_EDIT, METHOD_PATCH, {}, &HubSessionApi::handleUpdateHub);
	handler(Access::HUBS_EDIT, METHOD_POST, { Param::exact("favorite") }, &HubSessionApi::handleFavorite);
	handler(Access::HUBS_EDIT, METHOD_POST, { Param::exact("reconnect") }, &HubSessionApi::handleReconnect);
	handler(Access::HUBS_EDIT, METHOD_POST, { Param::exact("password") }, &HubSessionApi::handlePassword);
	handler(Access::HUBS_EDIT, METHOD_POST, { Param::exact("redirect") }, &HubSessionApi::handleRedirect);

	handler(Access::HUBS_VIEW, METHOD_GET, { Param::exact("counts") }, &HubSessionApi::handleGetCounts);
	handler(Access::HUBS_VIEW, METHOD_GET, { Param::exact("users"), Param::number("start_pos"), Param::number("max_count") }, &HubSessionApi::handleGetUsers);
	handler(Access::HUBS_VIEW, METHOD_GET, { Param::exact("users"), Param::base32("cid_param") }, &HubSessionApi::handleGetUserByCid);
	handler(Access::HUBS_VIEW, METHOD_GET, { Param::exact("users"), Param::number("id_param") }, &HubSessionApi::handleGetUserById);

	handler(Access::HUBS_SEND, METHOD_POST, { Param::exact("chat_message") }, &HubSessionApi::handlePostChatMessage);
	handler(Access::HUBS_EDIT, METHOD_POST, { Param::exact("status_message") }, &HubSessionApi::handlePostStatusMessage);
	handler(Access::HUBS_VIEW, METHOD_GET, { Param::exact("messages"), Param::number("max_count") }, &HubSessionApi::handleGetMessages);
	handler(Access::HUBS_VIEW, METHOD_POST, { Param::exact("messages"), Param::exact("read") }, &HubSessionApi::handleSetRead);
	handler(Access::HUBS_EDIT, METHOD_DELETE, { Param::exact("messages") }, &HubSessionApi::handleClearMessages);
	handler(Access::HUBS_VIEW, METHOD_GET, { Param::exact("messages"), Param::exact("highlights"), Param::number("id_param") }, &HubSessionApi::handleGetHighlight);
}

HubSessionApi::~HubSessionApi() { }

void HubSessionApi::onHubUpdated(const std::set<std::string>& fields) {
	if(!subscriptionActive("hub_updated")) {
		return;
	}

	const auto full = HubApi::serializeHub(hub);
	json data = json::object();
	for(const auto& f: fields) {
		auto i = full.find(f);
		if(i != full.end()) {
			data[f] = *i;
		}
	}

	if(!data.empty()) {
		send("hub_updated", data);
	}
}

void HubSessionApi::sendMessageCounts() {
	maybeSend("hub_updated", [this] {
		return json({ { "message_counts", hub->getChat().serializeCounts() } });
	});
}

void HubSessionApi::onChatMessage(const ChatEntryPtr& message) {
	maybeSend("hub_message", [&] { return ChatCache::serialize(*message); });
	sendMessageCounts();
}

void HubSessionApi::onStatusMessage(const ChatEntryPtr& message, const std::string& owner) {
	if(!owner.empty()) {
		// An answer to one session (it isn't kept in the chat, so the counts stay).
		if(owner == chatOwnerId(*session)) {
			maybeSend("hub_status", [&] { return ChatCache::serialize(*message); });
		}
		return;
	}

	maybeSend("hub_status", [&] { return ChatCache::serialize(*message); });
	sendMessageCounts();
}

void HubSessionApi::onTextCommand(const json& command) {
	maybeSend("hub_text_command", [&] { return command; });
}

void HubSessionApi::onUserAdded(const HubUserPtr& user) {
	userView.onItemAdded(user);
	maybeSend("hub_user_connected", [&] { return Serializer::serializeItem(user, HubUserUtils::propertyHandler); });
}

void HubSessionApi::onUserUpdated(const HubUserPtr& user, const PropertyIdSet& changed) {
	userView.onItemUpdated(user, changed);
	maybeSend("hub_user_updated", [&] { return Serializer::serializeItem(user, HubUserUtils::propertyHandler); });
}

void HubSessionApi::onUserRemoved(const HubUserPtr& user) {
	userView.onItemRemoved(user);
	maybeSend("hub_user_disconnected", [&] { return Serializer::serializeItem(user, HubUserUtils::propertyHandler); });
}

void HubSessionApi::onUsersCleared() {
	if(userView.isActive()) {
		userView.resetItems();
	}
}

void HubSessionApi::sendCountsIfChanged() {
	if(!subscriptionActive("hub_counts_updated")) {
		return;
	}

	const auto counts = hub->getCounts();
	{
		std::lock_guard<std::mutex> l(countsMutex);
		if(countsSent && counts.userCount == lastCounts.userCount && counts.shareSize == lastCounts.shareSize) {
			return;
		}

		lastCounts = counts;
		countsSent = true;
	}

	send("hub_counts_updated", HubApi::serializeCounts(counts));
}

int HubSessionApi::handleUpdateHub(ApiRequest& request) {
	const auto& body = request.getRequestBody();

	HubService::SettingsUpdate update;
	update.mainChatNotify = JsonUtil::getOptionalField<bool>("use_main_chat_notify", body);
	update.showJoins = JsonUtil::getOptionalField<bool>("show_joins", body);
	update.favShowJoins = JsonUtil::getOptionalField<bool>("fav_show_joins", body);

	const auto id = hub->getId();
	auto* server = session->getServer();
	return answerFromCore(request, [server, id, update]() -> json {
		if(!server->getHubService().applySettings(id, update)) {
			throw RequestException(status::not_found, "The hub was not found");
		}
		return json();
	});
}

int HubSessionApi::handleReconnect(ApiRequest& request) {
	const auto id = hub->getId();
	auto* server = session->getServer();
	return answerFromCore(request, [server, id]() -> json {
		if(!server->getHubService().reconnect(id)) {
			throw RequestException(status::not_found, "The hub was not found");
		}
		return json();
	});
}

int HubSessionApi::handlePassword(ApiRequest& request) {
	const auto password = JsonUtil::getField<std::string>("password", request.getRequestBody(), false);

	const auto id = hub->getId();
	auto* server = session->getServer();
	return answerFromCore(request, [server, id, password]() -> json {
		if(!server->getHubService().sendPassword(id, password)) {
			throw RequestException(status::not_found, "The hub was not found");
		}
		return json();
	});
}

int HubSessionApi::handleRedirect(ApiRequest& request) {
	const auto id = hub->getId();
	auto* server = session->getServer();
	return answerFromCore(request, [server, id]() -> json {
		return badRequestOnError([&]() -> json {
			server->getHubService().followRedirect(id);
			return json();
		});
	});
}

int HubSessionApi::handleFavorite(ApiRequest& request) {
	const auto s = hub->getSnapshot();
	const auto url = hub->getUrl();

	FavoriteHubUpdate update;
	update.name = s.name.empty() ? url : s.name;
	update.server = url;
	update.description = s.description;

	auto* server = session->getServer();
	return answerFromCore(request, [server, url, update]() -> json {
		auto& favorites = server->getFavoriteHubs();
		if(favorites.findIdByUrl(url)) {
			throw RequestException(status::bad_request, "This hub is already in the favorites");
		}
		return FavoriteHubApi::serialize(favorites.add(update));
	});
}

int HubSessionApi::handleGetCounts(ApiRequest& request) {
	request.setResponseBody(HubApi::serializeCounts(hub->getCounts()));
	return status::ok;
}

int HubSessionApi::handleGetUsers(ApiRequest& request) {
	const auto users = hub->getUsers();
	const auto start = static_cast<size_t>(request.getRangeParam("start_pos"));
	const auto count = static_cast<size_t>(request.getRangeParam("max_count"));

	auto list = json::array();
	for(size_t i = start; i < users.size() && i - start < count; ++i) {
		list.push_back(Serializer::serializeItem(users[i], HubUserUtils::propertyHandler));
	}

	request.setResponseBody(list);
	return status::ok;
}

int HubSessionApi::handleGetUserByCid(ApiRequest& request) {
	auto user = hub->findUserByCid(request.getStringParam("cid_param"));
	if(!user) {
		request.setResponseErrorStr("User was not found");
		return status::not_found;
	}

	request.setResponseBody(Serializer::serializeItem(user, HubUserUtils::propertyHandler));
	return status::ok;
}

int HubSessionApi::handleGetUserById(ApiRequest& request) {
	auto user = hub->findUser(static_cast<uint32_t>(request.getTokenParam()));
	if(!user) {
		request.setResponseErrorStr("User " + request.getStringParam("id_param") + " was not found");
		return status::not_found;
	}

	request.setResponseBody(Serializer::serializeItem(user, HubUserUtils::propertyHandler));
	return status::ok;
}

int HubSessionApi::handlePostChatMessage(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto text = JsonUtil::getField<std::string>("text", body, false);
	const auto thirdPerson = JsonUtil::getOptionalFieldDefault<bool>("third_person", body, false);

	const auto id = hub->getId();
	auto* server = session->getServer();
	HookService::throwIfRejected(server->getHooks().fire("hub_outgoing_message_hook",
		static_cast<int>(server->getSettings().get(WebServerSettings::OUTGOING_CHAT_MESSAGE_HOOK_TIMEOUT).num()),
		{ { "text", text }, { "third_person", thirdPerson }, { "hub_url", hub->getUrl() }, { "session_id", id } }));

	if(isChatCommand(text)) {
		// A command isn't chat: the clients that listen get it, the hub doesn't.
		auto command = chatCommandEvent(text, *session);
		if(!command.is_null()) {
			server->getHubService().postCommand(hub, command);
		}
		return status::no_content;
	}

	return answerFromCore(request, [server, id, text, thirdPerson]() -> json {
		server->getHubService().sendMessage(id, text, thirdPerson);
		return json();
	});
}

int HubSessionApi::handlePostStatusMessage(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto text = JsonUtil::getField<std::string>("text", body, false);
	const auto severity = EventApi::parseSeverity(JsonUtil::getField<std::string>("severity", body, false), "severity");
	const auto type = JsonUtil::getEnumFieldDefault("type", body, "system", statusTypes);
	const auto owner = JsonUtil::getOptionalFieldDefault<std::string>("owner", body, std::string());

	// The label tells who posted it.
	session->getServer()->getHubService().addStatus(hub, text, severity, type, session->getUser()->getUserName(), owner);
	return status::no_content;
}

int HubSessionApi::handleGetMessages(ApiRequest& request) {
	auto list = json::array();
	for(const auto& m: hub->getChat().getLast(static_cast<size_t>(request.getRangeParam("max_count")))) {
		list.push_back(ChatCache::serializeListed(*m));
	}

	request.setResponseBody(list);
	return status::ok;
}

int HubSessionApi::handleSetRead(ApiRequest&) {
	if(hub->getChat().setRead()) {
		sendMessageCounts();
	}
	return status::no_content;
}

int HubSessionApi::handleClearMessages(ApiRequest&) {
	if(hub->getChat().clear()) {
		sendMessageCounts();
	}
	return status::no_content;
}

int HubSessionApi::handleGetHighlight(ApiRequest& request) {
	auto highlight = hub->getChat().findHighlight(static_cast<uint32_t>(request.getTokenParam()));
	if(highlight.is_null()) {
		request.setResponseErrorStr("Message highlight " + request.getStringParam("id_param") + " was not found");
		return status::not_found;
	}

	request.setResponseBody(highlight);
	return status::ok;
}

// ---- HubApi --------------------------------------------------------------------------------------

HubApi::HubApi(Session* s) : HookApiModule(s, Access::HUBS_VIEW, Access::HUBS_EDIT), strand(*this) {
	createHook("hub_incoming_message_hook");
	createHook("hub_outgoing_message_hook");
	createSubscriptions({ "hub_created", "hub_removed", "hub_updated", "hub_counts_updated", "hub_message", "hub_status",
		"hub_text_command", "hub_user_connected", "hub_user_updated", "hub_user_disconnected" });

	handler(Access::HUBS_VIEW, METHOD_GET, {}, &HubApi::handleGetHubs);
	handler(Access::HUBS_EDIT, METHOD_POST, {}, &HubApi::handleConnect);
	handler(Access::HUBS_VIEW, METHOD_GET, { Param::exact("stats") }, &HubApi::handleGetStats);
	handler(Access::HUBS_VIEW, METHOD_POST, { Param::exact("find_by_url") }, &HubApi::handleFindByUrl);
	handler(Access::HUBS_SEND, METHOD_POST, { Param::exact("chat_message") }, &HubApi::handlePostChatMessage);
	handler(Access::HUBS_EDIT, METHOD_POST, { Param::exact("status_message") }, &HubApi::handlePostStatusMessage);

	handler(Access::HUBS_VIEW, METHOD_GET, { Param::number("id_param") }, &HubApi::handleGetHub);
	handler(Access::HUBS_EDIT, METHOD_DELETE, { Param::number("id_param") }, &HubApi::handleDeleteHub);
	// The rest of the path goes to the hub; it checks the permissions itself.
	handler(Access::ANY, METHOD_FORWARD, { Param::number("id_param") }, &HubApi::handleForward);

	auto& service = getService();
	service.addListener(this);
	for(const auto& hub: service.getHubs()) {
		addChild(hub);
	}

	countsTimer = createTimer([this] {
		for(const auto& c: getChildren()) {
			c->sendCountsIfChanged();
		}
	}, 1000);
	countsTimer->start(false);
}

HubApi::~HubApi() {
	getService().removeListener(this);
	countsTimer->stop(true);

	std::map<uint32_t, HubSessionApi::Ptr> old;
	{
		std::lock_guard<std::mutex> l(childMutex);
		old.swap(children);
	}
}

HubService& HubApi::getService() const noexcept {
	return session->getServer()->getHubService();
}

json HubApi::serializeSettings(const HubEntry::Snapshot& s) {
	return {
		{ "nick", s.myNick },
		{ "use_main_chat_notify", s.mainChatNotify },
		{ "show_joins", s.showJoins },
		{ "fav_show_joins", s.favShowJoins }
	};
}

json HubApi::serializeCounts(const HubEntry::Counts& counts) {
	return {
		{ "user_count", counts.userCount },
		{ "share_size", counts.shareSize }
	};
}

json HubApi::serializeHub(const HubEntry::Ptr& hub) {
	const auto s = hub->getSnapshot();
	uint32_t favoriteId = 0;
	if(auto* server = WebServerManager::getInstance()) {
		favoriteId = server->getFavoriteHubs().findIdByUrl(hub->getUrl());
	}
	return {
		{ "identity", {
			{ "name", s.name.empty() ? hub->getUrl() : s.name },
			{ "description", s.description },
			{ "supports", json::array() }
		} },
		{ "connect_state", hub->serializeConnectState() },
		{ "hub_url", hub->getUrl() },
		{ "id", hub->getId() },
		{ "favorite_hub", favoriteId ? json(favoriteId) : json() },
		{ "message_counts", hub->getChat().serializeCounts() },
		{ "encryption", s.secure ? json({ { "str", s.tlsInfo }, { "trusted", s.trusted } }) : json() },
		{ "settings", serializeSettings(s) },
		{ "share_profile", ShareProfileApi::serializeProfileSimple(hub->getUrl()) }
	};
}

HubSessionApi::Ptr HubApi::findChild(uint32_t id) const {
	std::lock_guard<std::mutex> l(childMutex);
	auto i = children.find(id);
	return i == children.end() ? nullptr : i->second;
}

std::vector<HubSessionApi::Ptr> HubApi::getChildren() const {
	std::vector<HubSessionApi::Ptr> ret;
	std::lock_guard<std::mutex> l(childMutex);
	for(const auto& c: children) {
		ret.push_back(c.second);
	}
	return ret;
}

HubSessionApi::Ptr HubApi::addChild(const HubEntry::Ptr& hub) {
	{
		auto existing = findChild(hub->getId());
		if(existing) {
			return existing;
		}
	}

	auto child = std::make_shared<HubSessionApi>(this, hub);
	std::lock_guard<std::mutex> l(childMutex);
	return children.emplace(hub->getId(), child).first->second;
}

void HubApi::removeChild(uint32_t id) {
	HubSessionApi::Ptr old;
	{
		std::lock_guard<std::mutex> l(childMutex);
		auto i = children.find(id);
		if(i == children.end()) {
			return;
		}

		old = i->second;
		children.erase(i);
	}
	// The child goes away here, outside the lock.
}

HubSessionApi::Ptr HubApi::getChild(ApiRequest& request) {
	const auto id = static_cast<uint32_t>(request.getTokenParam("id_param"));
	auto child = findChild(id);
	if(!child) {
		// A hub that was just created may not have its child yet.
		if(auto hub = getService().find(id)) {
			child = addChild(hub);
		}
	}

	if(!child) {
		throw RequestException(status::not_found, "Hub " + request.getStringParam("id_param") + " was not found");
	}
	return child;
}

int HubApi::handleGetHubs(ApiRequest& request) {
	auto list = json::array();
	for(const auto& h: getService().getHubs()) {
		list.push_back(serializeHub(h));
	}

	request.setResponseBody(list);
	return status::ok;
}

int HubApi::handleGetHub(ApiRequest& request) {
	request.setResponseBody(serializeHub(getChild(request)->getHub()));
	return status::ok;
}

int HubApi::handleForward(ApiRequest& request) {
	auto child = getChild(request);
	request.popParam();
	return child->handleRequest(request);
}

int HubApi::handleConnect(ApiRequest& request) {
	const auto url = JsonUtil::getField<std::string>("hub_url", request.getRequestBody(), false);
	if(!hasHubScheme(url)) {
		JsonUtil::throwError("hub_url", JsonException::ERROR_INVALID, "The address must start with adc://, adcs://, dchub:// or nmdcs://");
	}

	if(getService().findByUrl(url)) {
		request.setResponseErrorStr("Hub with the same URL exists already");
		return status::conflict;
	}

	auto* server = session->getServer();
	const auto sessionId = session->getId();
	return answerFromCore(request, [server, sessionId, url]() -> json {
		auto& service = server->getHubService();
		if(service.findByUrl(url)) {
			throw RequestException(status::conflict, "Hub with the same URL exists already");
		}

		badRequestOnError([&]() -> json {
			service.connect(url);
			return json();
		});

		auto entry = service.findByUrl(url);
		if(!entry) {
			throw std::runtime_error("The hub could not be opened");
		}

		// The client asks for the hub's own paths right after this, so its module has to exist already.
		if(auto s = server->getUserManager().getSession(sessionId)) {
			if(auto* module = dynamic_cast<HubApi*>(s->getModule("hubs"))) {
				module->addChild(entry);
			}
		}

		return serializeHub(entry);
	});
}

int HubApi::handleDeleteHub(ApiRequest& request) {
	auto child = getChild(request);
	if(!child->getHub()->isWebOwned()) {
		request.setResponseErrorStr("The hub is open in a window of the client and can only be closed there");
		return status::forbidden;
	}

	const auto id = child->getHub()->getId();
	auto* server = session->getServer();
	return answerFromCore(request, [server, id]() -> json {
		if(!server->getHubService().close(id)) {
			throw RequestException(status::not_found, "The hub was not found");
		}
		return json();
	});
}

int HubApi::handleFindByUrl(ApiRequest& request) {
	const auto url = JsonUtil::getField<std::string>("hub_url", request.getRequestBody(), false);
	auto hub = getService().findByUrl(url);
	if(!hub) {
		request.setResponseErrorStr("Hub " + url + " was not found");
		return status::not_found;
	}

	request.setResponseBody(serializeHub(hub));
	return status::ok;
}

int HubApi::handlePostChatMessage(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto text = JsonUtil::getField<std::string>("text", body, false);
	const auto thirdPerson = JsonUtil::getOptionalFieldDefault<bool>("third_person", body, false);

	auto* server = session->getServer();
	std::vector<uint32_t> ids;
	for(const auto& h: hubsFromUrls(getService(), body, true)) {
		HookService::throwIfRejected(server->getHooks().fire("hub_outgoing_message_hook",
			static_cast<int>(server->getSettings().get(WebServerSettings::OUTGOING_CHAT_MESSAGE_HOOK_TIMEOUT).num()),
			{ { "text", text }, { "third_person", thirdPerson }, { "hub_url", h->getUrl() }, { "session_id", h->getId() } }));

		if(isChatCommand(text)) {
			auto command = chatCommandEvent(text, *session);
			if(!command.is_null()) {
				// Nobody to answer to by name: the module-level call has no owner.
				command["owner"] = std::string();
				getService().postCommand(h, command);
			}
			continue;
		}

		ids.push_back(h->getId());
	}


	return answerFromCore(request, [server, ids, text, thirdPerson]() -> json {
		int sent = 0;
		for(auto id: ids) {
			try {
				server->getHubService().sendMessage(id, text, thirdPerson);
				sent++;
			} catch(const std::exception&) {
				// The ones that worked are counted.
			}
		}

		return { { "sent", sent } };
	});
}

int HubApi::handlePostStatusMessage(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto text = JsonUtil::getField<std::string>("text", body, false);
	const auto severity = EventApi::parseSeverity(JsonUtil::getField<std::string>("severity", body, false), "severity");
	const auto type = JsonUtil::getEnumFieldDefault("type", body, "system", statusTypes);

	const auto owner = JsonUtil::getOptionalFieldDefault<std::string>("owner", body, std::string());

	int sent = 0;
	for(const auto& h: hubsFromUrls(getService(), body, false)) {
		getService().addStatus(h, text, severity, type, session->getUser()->getUserName(), owner);
		sent++;
	}

	request.setResponseBody({ { "sent", sent } });
	return status::ok;
}

int HubApi::handleGetStats(ApiRequest& request) {
	int64_t totalUsers = 0, totalShare = 0;
	int adc = 0, nmdc = 0;
	std::set<std::string> uniqueCids, activeCids;
	std::map<std::string, int> clients;
	int64_t adcDown = 0, adcUp = 0;
	int adcUnique = 0;

	for(const auto& h: getService().getHubs()) {
		for(const auto& u: h->getUsers()) {
			const auto d = u->getData();
			if(d->hub || d->self) {
				continue;
			}

			totalUsers++;
			if(!uniqueCids.insert(d->cid).second) {
				continue;
			}

			totalShare += d->shareSize;
			if(d->flags.count("nmdc")) {
				nmdc++;
			} else {
				adc++;
				adcUnique++;
				adcDown += d->downloadSpeed;
				adcUp += d->uploadSpeed;
			}

			if(!d->flags.count("passive")) {
				activeCids.insert(d->cid);
			}

			if(!d->application.empty()) {
				clients[d->application]++;
			}
		}
	}

	if(totalUsers == 0) {
		return status::no_content;
	}

	json j = {
		{ "total_users", totalUsers },
		{ "total_share", totalShare },
		{ "unique_users", uniqueCids.size() },
		{ "adc_users", adc },
		{ "nmdc_users", nmdc },
		{ "active_users", activeCids.size() },
		{ "adc_down_per_user", adcUnique > 0 ? adcDown / adcUnique : 0 },
		{ "adc_up_per_user", adcUnique > 0 ? adcUp / adcUnique : 0 },
		{ "nmdc_speed_per_user", 0 },
		{ "clients", json::array() }
	};

	for(const auto& c: clients) {
		j["clients"].push_back({ { "name", c.first }, { "count", c.second } });
	}

	request.setResponseBody(j);
	return status::ok;
}

// ---- Events from the hubs ------------------------------------------------------------------------

void HubApi::postToChild(const HubEntry::Ptr& hub, std::function<void (HubSessionApi&)> f) {
	strand.post([this, hub, f = std::move(f)] {
		if(auto child = findChild(hub->getId())) {
			f(*child);
		}
	});
}

void HubApi::on(HubServiceListener::HubCreated, const HubEntry::Ptr& hub) noexcept {
	strand.post([this, hub] {
		addChild(hub);
		maybeSend("hub_created", [&] { return serializeHub(hub); });
	});
}

void HubApi::on(HubServiceListener::HubRemoved, const HubEntry::Ptr& hub) noexcept {
	strand.post([this, hub] {
		removeChild(hub->getId());
		maybeSend("hub_removed", [&] { return serializeHub(hub); });
	});
}

void HubApi::on(HubServiceListener::HubUpdated, const HubEntry::Ptr& hub, const std::set<std::string>& fields) noexcept {
	postToChild(hub, [fields](HubSessionApi& c) { c.onHubUpdated(fields); });
}

void HubApi::on(HubServiceListener::ChatMessageAdded, const HubEntry::Ptr& hub, const ChatEntryPtr& message) noexcept {
	postToChild(hub, [message](HubSessionApi& c) { c.onChatMessage(message); });
}

void HubApi::on(HubServiceListener::StatusMessageAdded, const HubEntry::Ptr& hub, const ChatEntryPtr& message, const std::string& owner) noexcept {
	postToChild(hub, [message, owner](HubSessionApi& c) { c.onStatusMessage(message, owner); });
}

void HubApi::on(HubServiceListener::ChatCommand, const HubEntry::Ptr& hub, const json& command) noexcept {
	postToChild(hub, [command](HubSessionApi& c) { c.onTextCommand(command); });
}

void HubApi::on(HubServiceListener::UserAdded, const HubEntry::Ptr& hub, const HubUserPtr& user) noexcept {
	postToChild(hub, [user](HubSessionApi& c) { c.onUserAdded(user); });
}

void HubApi::on(HubServiceListener::UserUpdated, const HubEntry::Ptr& hub, const HubUserPtr& user, const PropertyIdSet& changed) noexcept {
	postToChild(hub, [user, changed](HubSessionApi& c) { c.onUserUpdated(user, changed); });
}

void HubApi::on(HubServiceListener::UserRemoved, const HubEntry::Ptr& hub, const HubUserPtr& user) noexcept {
	postToChild(hub, [user](HubSessionApi& c) { c.onUserRemoved(user); });
}

void HubApi::on(HubServiceListener::UsersCleared, const HubEntry::Ptr& hub) noexcept {
	postToChild(hub, [](HubSessionApi& c) { c.onUsersCleared(); });
}

}
}
