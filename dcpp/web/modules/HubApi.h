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

#ifndef DCPLUSPLUS_DCPP_WEB_HUB_API_H
#define DCPLUSPLUS_DCPP_WEB_HUB_API_H

#include <dcpp/web/api/AsyncStrand.h>
#include <dcpp/web/api/EntityModule.h>
#include <dcpp/web/api/HookApiModule.h>
#include <dcpp/web/api/ListViewController.h>
#include <dcpp/web/modules/HubService.h>

#include <map>
#include <memory>
#include <mutex>

namespace dcpp {
namespace web {

class HubApi;

/** One hub in the "hubs" module: hubs/<id>/..., its chat and its user list. */
class HubSessionApi : public EntityModule {
public:
	typedef std::shared_ptr<HubSessionApi> Ptr;

	HubSessionApi(HubApi* parent, const HubEntry::Ptr& hub);
	~HubSessionApi() override;

	const HubEntry::Ptr& getHub() const noexcept { return hub; }

	void onHubUpdated(const std::set<std::string>& fields);
	void onChatMessage(const ChatEntryPtr& message);
	void onStatusMessage(const ChatEntryPtr& message, const std::string& owner);
	void onTextCommand(const json& command);
	void onUserAdded(const HubUserPtr& user);
	void onUserUpdated(const HubUserPtr& user, const PropertyIdSet& changed);
	void onUserRemoved(const HubUserPtr& user);
	void onUsersCleared();
	/** Send hub_counts_updated if the counts changed since the last time. */
	void sendCountsIfChanged();

private:
	int handleUpdateHub(ApiRequest& request);
	int handleReconnect(ApiRequest& request);
	int handlePassword(ApiRequest& request);
	int handleRedirect(ApiRequest& request);
	int handleFavorite(ApiRequest& request);
	int handleGetCounts(ApiRequest& request);
	int handleGetUsers(ApiRequest& request);
	int handleGetUserByCid(ApiRequest& request);
	int handleGetUserById(ApiRequest& request);

	int handlePostChatMessage(ApiRequest& request);
	int handlePostStatusMessage(ApiRequest& request);
	int handleGetMessages(ApiRequest& request);
	int handleSetRead(ApiRequest& request);
	int handleClearMessages(ApiRequest& request);
	int handleGetHighlight(ApiRequest& request);

	void sendMessageCounts();

	const HubEntry::Ptr hub;
	ListViewController<HubUserPtr> userView;

	std::mutex countsMutex;
	HubEntry::Counts lastCounts;
	bool countsSent = false;
};

/** "hubs": the hubs the client is in or opens, and chat in them. */
class HubApi : public HookApiModule, private HubServiceListener {
public:
	explicit HubApi(Session* session);
	~HubApi() override;

	static json serializeHub(const HubEntry::Ptr& hub);
	static json serializeCounts(const HubEntry::Counts& counts);
	static json serializeSettings(const HubEntry::Snapshot& snapshot);

	HubSessionApi::Ptr findChild(uint32_t id) const;
	HubService& getService() const noexcept;

private:
	friend class HubSessionApi;

	int handleGetHubs(ApiRequest& request);
	int handleConnect(ApiRequest& request);
	int handleGetStats(ApiRequest& request);
	int handleFindByUrl(ApiRequest& request);
	int handlePostChatMessage(ApiRequest& request);
	int handlePostStatusMessage(ApiRequest& request);
	int handleGetHub(ApiRequest& request);
	int handleDeleteHub(ApiRequest& request);
	int handleForward(ApiRequest& request);

	HubSessionApi::Ptr getChild(ApiRequest& request);
	HubSessionApi::Ptr addChild(const HubEntry::Ptr& hub);
	void removeChild(uint32_t id);
	std::vector<HubSessionApi::Ptr> getChildren() const;

	// HubServiceListener; these run on core threads, so they only queue the work.
	void on(HubServiceListener::HubCreated, const HubEntry::Ptr& hub) noexcept override;
	void on(HubServiceListener::HubRemoved, const HubEntry::Ptr& hub) noexcept override;
	void on(HubServiceListener::HubUpdated, const HubEntry::Ptr& hub, const std::set<std::string>& fields) noexcept override;
	void on(HubServiceListener::ChatMessageAdded, const HubEntry::Ptr& hub, const ChatEntryPtr& message) noexcept override;
	void on(HubServiceListener::StatusMessageAdded, const HubEntry::Ptr& hub, const ChatEntryPtr& message, const std::string& owner) noexcept override;
	void on(HubServiceListener::ChatCommand, const HubEntry::Ptr& hub, const json& command) noexcept override;
	void on(HubServiceListener::UserAdded, const HubEntry::Ptr& hub, const HubUserPtr& user) noexcept override;
	void on(HubServiceListener::UserUpdated, const HubEntry::Ptr& hub, const HubUserPtr& user, const PropertyIdSet& changed) noexcept override;
	void on(HubServiceListener::UserRemoved, const HubEntry::Ptr& hub, const HubUserPtr& user) noexcept override;
	void on(HubServiceListener::UsersCleared, const HubEntry::Ptr& hub) noexcept override;

	/** Run f on the child of the hub, in order with the other events. */
	void postToChild(const HubEntry::Ptr& hub, std::function<void (HubSessionApi&)> f);

	AsyncStrand strand;
	mutable std::mutex childMutex;
	std::map<uint32_t, HubSessionApi::Ptr> children;
	std::shared_ptr<Timer> countsTimer;
};

}
}

#endif
