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
#include <dcpp/web/modules/PrivateChatApi.h>

#include <dcpp/hub/ClientManager.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/EventApi.h>
#include <dcpp/web/modules/UserUtils.h>

namespace dcpp {
namespace web {

namespace {

typedef ApiModule::Param Param;

const std::vector<std::string> statusTypes = { "system", "private", "server", "spam", "history" };

}

// ---- PrivateChatSessionApi -----------------------------------------------------------------------

PrivateChatSessionApi::PrivateChatSessionApi(PrivateChatApi* parent, const PrivateChatEntry::Ptr& chat) :
	EntityModule(parent, chat->getId()), chat(chat)
{
	createSubscriptions({ "private_chat_updated", "private_chat_message", "private_chat_status", "private_chat_text_command" });

	handler(Access::PRIVATE_CHAT_EDIT, METHOD_PATCH, {}, &PrivateChatSessionApi::handleUpdateChat);

	handler(Access::PRIVATE_CHAT_EDIT, METHOD_POST, { Param::exact("ccpm") }, &PrivateChatSessionApi::handleCcpm);
	handler(Access::PRIVATE_CHAT_EDIT, METHOD_DELETE, { Param::exact("ccpm") }, &PrivateChatSessionApi::handleCcpm);

	handler(Access::PRIVATE_CHAT_SEND, METHOD_POST, { Param::exact("typing") }, &PrivateChatSessionApi::handleTyping);
	handler(Access::PRIVATE_CHAT_SEND, METHOD_DELETE, { Param::exact("typing") }, &PrivateChatSessionApi::handleTyping);

	handler(Access::PRIVATE_CHAT_SEND, METHOD_POST, { Param::exact("chat_message") }, &PrivateChatSessionApi::handlePostChatMessage);
	handler(Access::PRIVATE_CHAT_EDIT, METHOD_POST, { Param::exact("status_message") }, &PrivateChatSessionApi::handlePostStatusMessage);
	handler(Access::PRIVATE_CHAT_VIEW, METHOD_GET, { Param::exact("messages"), Param::number("max_count") }, &PrivateChatSessionApi::handleGetMessages);
	handler(Access::PRIVATE_CHAT_VIEW, METHOD_POST, { Param::exact("messages"), Param::exact("read") }, &PrivateChatSessionApi::handleSetRead);
	handler(Access::PRIVATE_CHAT_EDIT, METHOD_DELETE, { Param::exact("messages") }, &PrivateChatSessionApi::handleClearMessages);
	handler(Access::PRIVATE_CHAT_VIEW, METHOD_GET, { Param::exact("messages"), Param::exact("highlights"), Param::number("id_param") }, &PrivateChatSessionApi::handleGetHighlight);
}

PrivateChatSessionApi::~PrivateChatSessionApi() { }

void PrivateChatSessionApi::onChatUpdated(const std::set<std::string>& fields) {
	if(!subscriptionActive("private_chat_updated")) {
		return;
	}

	const auto full = PrivateChatApi::serializeChat(chat);
	json data = json::object();
	for(const auto& f: fields) {
		auto i = full.find(f);
		if(i != full.end()) {
			data[f] = *i;
		}
	}

	if(!data.empty()) {
		send("private_chat_updated", data);
	}
}

void PrivateChatSessionApi::sendMessageCounts() {
	maybeSend("private_chat_updated", [this] {
		return json({ { "message_counts", chat->getChat().serializeCounts() } });
	});
}

void PrivateChatSessionApi::onChatMessage(const ChatEntryPtr& message) {
	maybeSend("private_chat_message", [&] { return ChatCache::serialize(*message); });
	sendMessageCounts();
}

void PrivateChatSessionApi::onStatusMessage(const ChatEntryPtr& message, const std::string& owner) {
	if(!owner.empty()) {
		// An answer to one session (it isn't kept in the chat, so the counts stay).
		if(owner == chatOwnerId(*session)) {
			maybeSend("private_chat_status", [&] { return ChatCache::serialize(*message); });
		}
		return;
	}

	maybeSend("private_chat_status", [&] { return ChatCache::serialize(*message); });
	sendMessageCounts();
}

void PrivateChatSessionApi::onTextCommand(const json& command) {
	maybeSend("private_chat_text_command", [&] { return command; });
}

int PrivateChatSessionApi::handleUpdateChat(ApiRequest& request) {
	const auto url = JsonUtil::getOptionalField<std::string>("hub_url", request.getRequestBody());
	if(url) {
		session->getServer()->getPrivateChatService().setHubUrl(chat->getId(), *url);
	}
	return status::no_content;
}

int PrivateChatSessionApi::handleCcpm(ApiRequest& request) {
	request.setResponseErrorStr("Direct (CCPM) chat connections aren't available through the web API");
	return status::not_implemented;
}

int PrivateChatSessionApi::handleTyping(ApiRequest&) {
	// Typing notices only exist on direct connections.
	return status::no_content;
}

namespace {

void fireOutgoingHook(WebServerManager& server, const UserPtr& user, const std::string& hubUrl, const std::string& text, bool thirdPerson) {
	if(!server.getHooks().hasSubscribers("private_chat_outgoing_message_hook")) {
		return;
	}

	HookService::throwIfRejected(server.getHooks().fire("private_chat_outgoing_message_hook",
		static_cast<int>(server.getSettings().get(WebServerSettings::OUTGOING_CHAT_MESSAGE_HOOK_TIMEOUT).num()),
		{ { "text", text }, { "third_person", thirdPerson }, { "echo", false }, { "user", UserUtils::serializeHintedUser(user, hubUrl) } }));
}

}

int PrivateChatSessionApi::handlePostChatMessage(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto text = JsonUtil::getField<std::string>("text", body, false);
	const auto thirdPerson = JsonUtil::getOptionalFieldDefault<bool>("third_person", body, false);

	const auto id = chat->getId();
	auto* server = session->getServer();
	fireOutgoingHook(*server, chat->getUser(), chat->getHubUrl(), text, thirdPerson);

	if(isChatCommand(text)) {
		// A command isn't chat: the clients that listen get it, the user doesn't.
		auto command = chatCommandEvent(text, *session);
		if(!command.is_null()) {
			server->getPrivateChatService().postCommand(chat, command);
		}
		return status::no_content;
	}

	return answerFromCore(request, [server, id, text, thirdPerson]() -> json {
		server->getPrivateChatService().sendMessage(id, text, thirdPerson);
		return json();
	});
}

int PrivateChatSessionApi::handlePostStatusMessage(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto text = JsonUtil::getField<std::string>("text", body, false);
	const auto severity = EventApi::parseSeverity(JsonUtil::getField<std::string>("severity", body, false), "severity");
	const auto type = JsonUtil::getEnumFieldDefault("type", body, "system", statusTypes);

	const auto owner = JsonUtil::getOptionalFieldDefault<std::string>("owner", body, std::string());

	// The label tells who posted it.
	session->getServer()->getPrivateChatService().addStatus(chat, text, severity, type, session->getUser()->getUserName(), owner);
	return status::no_content;
}

int PrivateChatSessionApi::handleGetMessages(ApiRequest& request) {
	auto list = json::array();
	for(const auto& m: chat->getChat().getLast(static_cast<size_t>(request.getRangeParam("max_count")))) {
		list.push_back(ChatCache::serializeListed(*m));
	}

	request.setResponseBody(list);
	return status::ok;
}

int PrivateChatSessionApi::handleSetRead(ApiRequest&) {
	if(chat->getChat().setRead()) {
		sendMessageCounts();
	}
	return status::no_content;
}

int PrivateChatSessionApi::handleClearMessages(ApiRequest&) {
	if(chat->getChat().clear()) {
		sendMessageCounts();
	}
	return status::no_content;
}

int PrivateChatSessionApi::handleGetHighlight(ApiRequest& request) {
	auto highlight = chat->getChat().findHighlight(static_cast<uint32_t>(request.getTokenParam()));
	if(highlight.is_null()) {
		request.setResponseErrorStr("Message highlight " + request.getStringParam("id_param") + " was not found");
		return status::not_found;
	}

	request.setResponseBody(highlight);
	return status::ok;
}

// ---- PrivateChatApi ------------------------------------------------------------------------------

PrivateChatApi::PrivateChatApi(Session* s) : HookApiModule(s, Access::PRIVATE_CHAT_VIEW, Access::PRIVATE_CHAT_EDIT), strand(*this) {
	createHook("private_chat_incoming_message_hook");
	createHook("private_chat_outgoing_message_hook");
	createSubscriptions({ "private_chat_created", "private_chat_removed", "private_chat_updated", "private_chat_message", "private_chat_status",
		"private_chat_text_command" });

	handler(Access::PRIVATE_CHAT_VIEW, METHOD_GET, {}, &PrivateChatApi::handleGetChats);
	handler(Access::PRIVATE_CHAT_EDIT, METHOD_POST, {}, &PrivateChatApi::handlePostChat);
	handler(Access::PRIVATE_CHAT_SEND, METHOD_POST, { Param::exact("chat_message") }, &PrivateChatApi::handlePostMessage);

	handler(Access::PRIVATE_CHAT_VIEW, METHOD_GET, { Param::base32("id_param") }, &PrivateChatApi::handleGetChat);
	handler(Access::PRIVATE_CHAT_EDIT, METHOD_DELETE, { Param::base32("id_param") }, &PrivateChatApi::handleDeleteChat);
	handler(Access::ANY, METHOD_FORWARD, { Param::base32("id_param") }, &PrivateChatApi::handleForward);

	auto& service = getService();
	service.addListener(this);
	for(const auto& chat: service.getChats()) {
		addChild(chat);
	}
}

PrivateChatApi::~PrivateChatApi() {
	getService().removeListener(this);

	std::map<std::string, PrivateChatSessionApi::Ptr> old;
	{
		std::lock_guard<std::mutex> l(childMutex);
		old.swap(children);
	}
}

PrivateChatService& PrivateChatApi::getService() const noexcept {
	return session->getServer()->getPrivateChatService();
}

json PrivateChatApi::serializeCcpmState() {
	return {
		{ "id", "disconnected" },
		{ "str", "Disconnected" },
		{ "encryption", nullptr }
	};
}

json PrivateChatApi::serializeChat(const PrivateChatEntry::Ptr& chat) {
	return {
		{ "id", chat->getId() },
		{ "user", UserUtils::serializeHintedUser(chat->getUser(), chat->getHubUrl()) },
		{ "ccpm_state", serializeCcpmState() },
		{ "message_counts", chat->getChat().serializeCounts() }
	};
}

PrivateChatSessionApi::Ptr PrivateChatApi::findChild(const std::string& cid) const {
	std::lock_guard<std::mutex> l(childMutex);
	auto i = children.find(cid);
	return i == children.end() ? nullptr : i->second;
}

PrivateChatSessionApi::Ptr PrivateChatApi::addChild(const PrivateChatEntry::Ptr& chat) {
	if(auto existing = findChild(chat->getId())) {
		return existing;
	}

	auto child = std::make_shared<PrivateChatSessionApi>(this, chat);
	std::lock_guard<std::mutex> l(childMutex);
	return children.emplace(chat->getId(), child).first->second;
}

void PrivateChatApi::removeChild(const std::string& cid) {
	PrivateChatSessionApi::Ptr old;
	{
		std::lock_guard<std::mutex> l(childMutex);
		auto i = children.find(cid);
		if(i == children.end()) {
			return;
		}

		old = i->second;
		children.erase(i);
	}
}

PrivateChatSessionApi::Ptr PrivateChatApi::getChild(ApiRequest& request) {
	const auto& cid = request.getStringParam("id_param");
	auto child = findChild(cid);
	if(!child) {
		if(auto chat = getService().find(cid)) {
			child = addChild(chat);
		}
	}

	if(!child) {
		throw RequestException(status::not_found, "Chat " + cid + " was not found");
	}
	return child;
}

int PrivateChatApi::handleGetChats(ApiRequest& request) {
	auto list = json::array();
	for(const auto& c: getService().getChats()) {
		list.push_back(serializeChat(c));
	}

	request.setResponseBody(list);
	return status::ok;
}

int PrivateChatApi::handleGetChat(ApiRequest& request) {
	request.setResponseBody(serializeChat(getChild(request)->getChat()));
	return status::ok;
}

int PrivateChatApi::handleDeleteChat(ApiRequest& request) {
	getService().close(getChild(request)->getChat()->getId());
	return status::no_content;
}

int PrivateChatApi::handleForward(ApiRequest& request) {
	auto child = getChild(request);
	request.popParam();
	return child->handleRequest(request);
}

int PrivateChatApi::handlePostChat(ApiRequest& request) {
	const auto input = UserUtils::readUser(request.getRequestBody());

	bool created = false;
	auto chat = getService().open(input.user, input.hubUrl, &created);
	if(!chat) {
		request.setResponseErrorStr("There are too many chats open");
		return status::service_unavailable;
	}

	if(!created) {
		request.setResponseErrorStr("Chat session exists");
		return status::conflict;
	}

	addChild(chat);
	request.setResponseBody(serializeChat(chat));
	return status::ok;
}

int PrivateChatApi::handlePostMessage(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto input = UserUtils::readUser(body);
	const auto text = JsonUtil::getField<std::string>("text", body, false);
	const auto thirdPerson = JsonUtil::getOptionalFieldDefault<bool>("third_person", body, false);

	const auto cid = input.user->getCID().toBase32();
	const auto hubUrl = input.hubUrl;
	auto* server = session->getServer();
	fireOutgoingHook(*server, input.user, hubUrl, text, thirdPerson);
	return answerFromCore(request, [server, cid, hubUrl, text, thirdPerson]() -> json {
		server->getHubService().sendPrivateMessage(cid, hubUrl, text, thirdPerson);
		return json();
	});
}

void PrivateChatApi::postToChild(const PrivateChatEntry::Ptr& chat, std::function<void (PrivateChatSessionApi&)> f) {
	strand.post([this, chat, f = std::move(f)] {
		if(auto child = findChild(chat->getId())) {
			f(*child);
		}
	});
}

void PrivateChatApi::on(PrivateChatServiceListener::ChatCreated, const PrivateChatEntry::Ptr& chat) noexcept {
	strand.post([this, chat] {
		addChild(chat);
		maybeSend("private_chat_created", [&] { return serializeChat(chat); });
	});
}

void PrivateChatApi::on(PrivateChatServiceListener::ChatRemoved, const PrivateChatEntry::Ptr& chat) noexcept {
	strand.post([this, chat] {
		removeChild(chat->getId());
		maybeSend("private_chat_removed", [&] { return serializeChat(chat); });
	});
}

void PrivateChatApi::on(PrivateChatServiceListener::ChatUpdated, const PrivateChatEntry::Ptr& chat, const std::set<std::string>& fields) noexcept {
	postToChild(chat, [fields](PrivateChatSessionApi& c) { c.onChatUpdated(fields); });
}

void PrivateChatApi::on(PrivateChatServiceListener::ChatMessageAdded, const PrivateChatEntry::Ptr& chat, const ChatEntryPtr& message) noexcept {
	postToChild(chat, [message](PrivateChatSessionApi& c) { c.onChatMessage(message); });
}

void PrivateChatApi::on(PrivateChatServiceListener::StatusMessageAdded, const PrivateChatEntry::Ptr& chat, const ChatEntryPtr& message, const std::string& owner) noexcept {
	postToChild(chat, [message, owner](PrivateChatSessionApi& c) { c.onStatusMessage(message, owner); });
}

void PrivateChatApi::on(PrivateChatServiceListener::ChatCommand, const PrivateChatEntry::Ptr& chat, const json& command) noexcept {
	postToChild(chat, [command](PrivateChatSessionApi& c) { c.onTextCommand(command); });
}

}
}
