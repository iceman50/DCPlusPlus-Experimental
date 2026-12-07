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

#ifndef DCPLUSPLUS_DCPP_WEB_PRIVATE_CHAT_API_H
#define DCPLUSPLUS_DCPP_WEB_PRIVATE_CHAT_API_H

#include <dcpp/web/api/AsyncStrand.h>
#include <dcpp/web/api/EntityModule.h>
#include <dcpp/web/api/HookApiModule.h>
#include <dcpp/web/modules/PrivateChatService.h>

#include <map>
#include <memory>
#include <mutex>

namespace dcpp {
namespace web {

class PrivateChatApi;

/** One conversation in the "private_chat" module: private_chat/<cid>/... */
class PrivateChatSessionApi : public EntityModule {
public:
	typedef std::shared_ptr<PrivateChatSessionApi> Ptr;

	PrivateChatSessionApi(PrivateChatApi* parent, const PrivateChatEntry::Ptr& chat);
	~PrivateChatSessionApi() override;

	const PrivateChatEntry::Ptr& getChat() const noexcept { return chat; }

	void onChatUpdated(const std::set<std::string>& fields);
	void onChatMessage(const ChatEntryPtr& message);
	void onStatusMessage(const ChatEntryPtr& message, const std::string& owner);
	void onTextCommand(const json& command);

private:
	int handleUpdateChat(ApiRequest& request);
	int handleCcpm(ApiRequest& request);
	int handleTyping(ApiRequest& request);

	int handlePostChatMessage(ApiRequest& request);
	int handlePostStatusMessage(ApiRequest& request);
	int handleGetMessages(ApiRequest& request);
	int handleSetRead(ApiRequest& request);
	int handleClearMessages(ApiRequest& request);
	int handleGetHighlight(ApiRequest& request);

	void sendMessageCounts();

	const PrivateChatEntry::Ptr chat;
};

/** "private_chat": conversations with single users. */
class PrivateChatApi : public HookApiModule, private PrivateChatServiceListener {
public:
	explicit PrivateChatApi(Session* session);
	~PrivateChatApi() override;

	static json serializeChat(const PrivateChatEntry::Ptr& chat);
	static json serializeCcpmState();

	PrivateChatSessionApi::Ptr findChild(const std::string& cid) const;
	PrivateChatService& getService() const noexcept;

private:
	int handleGetChats(ApiRequest& request);
	int handlePostChat(ApiRequest& request);
	int handlePostMessage(ApiRequest& request);
	int handleGetChat(ApiRequest& request);
	int handleDeleteChat(ApiRequest& request);
	int handleForward(ApiRequest& request);

	PrivateChatSessionApi::Ptr getChild(ApiRequest& request);
	PrivateChatSessionApi::Ptr addChild(const PrivateChatEntry::Ptr& chat);
	void removeChild(const std::string& cid);
	void postToChild(const PrivateChatEntry::Ptr& chat, std::function<void (PrivateChatSessionApi&)> f);

	void on(PrivateChatServiceListener::ChatCreated, const PrivateChatEntry::Ptr& chat) noexcept override;
	void on(PrivateChatServiceListener::ChatRemoved, const PrivateChatEntry::Ptr& chat) noexcept override;
	void on(PrivateChatServiceListener::ChatUpdated, const PrivateChatEntry::Ptr& chat, const std::set<std::string>& fields) noexcept override;
	void on(PrivateChatServiceListener::ChatMessageAdded, const PrivateChatEntry::Ptr& chat, const ChatEntryPtr& message) noexcept override;
	void on(PrivateChatServiceListener::StatusMessageAdded, const PrivateChatEntry::Ptr& chat, const ChatEntryPtr& message, const std::string& owner) noexcept override;
	void on(PrivateChatServiceListener::ChatCommand, const PrivateChatEntry::Ptr& chat, const json& command) noexcept override;

	AsyncStrand strand;
	mutable std::mutex childMutex;
	std::map<std::string, PrivateChatSessionApi::Ptr> children;
};

}
}

#endif
