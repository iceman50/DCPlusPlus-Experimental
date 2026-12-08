/*
 * Copyright (C) 2011-2024 AirDC++ Project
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

#ifndef DCPLUSPLUS_DCPP_WEB_SEARCH_API_H
#define DCPLUSPLUS_DCPP_WEB_SEARCH_API_H

#include <dcpp/web/api/AsyncStrand.h>
#include <dcpp/web/api/EntityModule.h>
#include <dcpp/web/api/HookApiModule.h>
#include <dcpp/web/api/ListViewController.h>
#include <dcpp/web/modules/SearchService.h>

#include <map>
#include <memory>
#include <mutex>

namespace dcpp {
namespace web {

class SearchApi;

/** The properties of the results in a "search_view". */
class SearchUtils {
public:
	static const PropertyList properties;
	static const PropertyItemHandler<SearchResultGroup::Ptr> propertyHandler;

	enum Properties {
		PROP_NAME,
		PROP_RELEVANCE,
		PROP_HITS,
		PROP_USERS,
		PROP_TYPE,
		PROP_SIZE,
		PROP_DATE,
		PROP_PATH,
		PROP_CONNECTION,
		PROP_SLOTS,
		PROP_TTH,
		PROP_DUPE,
		PROP_LAST
	};

	static json serializeProperty(const SearchResultGroup::Ptr& item, int property);
	static std::string getStringInfo(const SearchResultGroup::Ptr& item, int property);
	static double getNumericInfo(const SearchResultGroup::Ptr& item, int property);
	static int compareItems(const SearchResultGroup::Ptr& a, const SearchResultGroup::Ptr& b, int property);

	/** The dupe of a file as { id, paths }, or null. */
	static json serializeFileDupe(int dupe, const TTHValue& tth);
};

/** One search of the "search" module: search/<id>/... */
class SearchSessionApi : public EntityModule, private SearchInstanceListener {
public:
	typedef std::shared_ptr<SearchSessionApi> Ptr;

	SearchSessionApi(SearchApi* parent, const SearchInstance::Ptr& instance);
	~SearchSessionApi() override;

	const SearchInstance::Ptr& getInstance() const noexcept { return instance; }

	// These run in order with each other, on a worker.
	void onGroupAdded(const SearchResultGroup::Ptr& group);
	void onChildAdded(const SearchResultGroup::Ptr& group);
	void onUserResult(const SearchResultPtr& result, const SearchResultGroup::Ptr& parent);
	void onReset();
	void onHubSearchQueued(const std::string& searchToken, uint64_t queueTime, size_t count);
	void onHubSearchSent(const std::string& searchToken, int sent);

	static json serializeSearchResult(const SearchResultPtr& result);
	static json serializeQuery(const std::optional<SearchQueryInfo>& query);

private:
	void on(SearchInstanceListener::GroupAdded, const SearchResultGroup::Ptr& group) noexcept override;
	void on(SearchInstanceListener::ChildAdded, const SearchResultGroup::Ptr& group, const SearchResultPtr& child) noexcept override;
	void on(SearchInstanceListener::UserResult, const SearchResultPtr& result, const SearchResultGroup::Ptr& parent) noexcept override;
	void on(SearchInstanceListener::Reset) noexcept override;
	void on(SearchInstanceListener::HubSearchQueued, const std::string& searchToken, uint64_t queueTime, size_t count) noexcept override;
	void on(SearchInstanceListener::HubSearchSent, const std::string& searchToken, int sent) noexcept override;

	int handlePostHubSearch(ApiRequest& request);
	int handlePostUserSearch(ApiRequest& request);
	int handleGetResults(ApiRequest& request);
	int handleGetResult(ApiRequest& request);
	int handleDownload(ApiRequest& request);
	int handleGetChildren(ApiRequest& request);

	SearchResultGroup::Ptr getResult(ApiRequest& request) const;
	static json serializeQueueInfo(const SearchInstance::Ptr& instance, const std::string& searchToken, uint64_t queueTime, size_t count);

	SearchApi* const parent;
	const SearchInstance::Ptr instance;
	ListViewController<SearchResultGroup::Ptr> searchView;
};

/** "search": the searches a client has open, their results and the search types. */
class SearchApi : public HookApiModule, private SearchServiceListener, private SearchManagerListener {
public:
	explicit SearchApi(Session* session);
	~SearchApi() override;

	static json serializeInstance(const SearchInstance::Ptr& instance, SearchService& service);
	static json serializeSearchType(const std::string& key, const StringList& extensions);

	SearchService& getService() const noexcept;

	/** Run f on the child of the instance, in order with the other events. */
	void postToChild(uint32_t id, std::function<void (SearchSessionApi&)> f);

private:
	friend class SearchSessionApi;

	int handleCreateInstance(ApiRequest& request);
	int handleGetInstances(ApiRequest& request);
	int handleGetInstance(ApiRequest& request);
	int handleDeleteInstance(ApiRequest& request);
	int handleForward(ApiRequest& request);

	int handleGetTypes(ApiRequest& request);
	int handleGetType(ApiRequest& request);
	int handlePostType(ApiRequest& request);
	int handleUpdateType(ApiRequest& request);
	int handleRemoveType(ApiRequest& request);

	std::string createOwnerId(const std::string& suffix) const;
	SearchSessionApi::Ptr findChild(uint32_t id) const;
	SearchSessionApi::Ptr getChild(ApiRequest& request);
	SearchSessionApi::Ptr addChild(const SearchInstance::Ptr& instance);
	void removeChild(uint32_t id);

	// SearchServiceListener
	void on(SearchServiceListener::InstanceCreated, const SearchInstance::Ptr& instance) noexcept override;
	void on(SearchServiceListener::InstanceRemoved, const SearchInstance::Ptr& instance) noexcept override;
	void on(SearchServiceListener::TypesChanged) noexcept override;

	// SearchManagerListener: what other users search for in the share
	void on(SearchManagerListener::SR, const SearchResultPtr&) noexcept override { }
	void on(SearchManagerListener::IncomingAdcSearch, const Client* client, const OnlineUser& user, const StringList& params, const SearchResultList& results) noexcept override;
	void on(SearchManagerListener::IncomingNmdcSearch, const Client* client, const std::string& search, int searchType, int64_t size, int fileType, const SearchResultList& results) noexcept override;
	/** Tell the client that listens (on the strand); the query is the "query" of the event. */
	void sendIncomingSearch(const Client* client, const std::string& hubUrl, const UserPtr& user, json query, const SearchResultList& results);

	AsyncStrand strand;
	mutable std::mutex childMutex;
	std::map<uint32_t, SearchSessionApi::Ptr> children;
};

}
}

#endif
