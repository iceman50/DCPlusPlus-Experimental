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

#ifndef DCPLUSPLUS_DCPP_WEB_SEARCH_SERVICE_H
#define DCPLUSPLUS_DCPP_WEB_SEARCH_SERVICE_H

#include <dcpp/core/Speaker.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/forward.h>
#include <dcpp/hash/value/MerkleTree.h>
#include <dcpp/search/SearchManager.h>
#include <dcpp/search/SearchManagerListener.h>
#include <dcpp/search/SearchResult.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/user/HintedUser.h>
#include <dcpp/web/api/OrderedTasks.h>

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

class Timer;
class WebServerManager;

/** What a client asked to search for. */
struct SearchQueryInfo {
	std::string pattern;
	std::optional<int64_t> minSize;
	std::optional<int64_t> maxSize;
	/** As the API names the type: "any", "audio", ..., "directory", "tth", "file" or the id of a custom type. */
	std::string fileType = "any";
	std::vector<std::string> extensions;
	std::vector<std::string> excluded;
};

/** The kinds of dupes a result can be. The numbers are only for sorting. */
enum SearchDupe {
	SEARCH_DUPE_NONE,
	SEARCH_DUPE_SHARE_FULL,
	SEARCH_DUPE_QUEUE_FULL,
	SEARCH_DUPE_SHARE_QUEUE,
	SEARCH_DUPE_SHARE_PARTIAL
};

/**
 * The results of one search that are the same file (by hash) or the same directory (by name), from
 * the users that have them. Results from users that were found already are not added again.
 */
class SearchResultGroup {
public:
	typedef std::shared_ptr<SearchResultGroup> Ptr;

	SearchResultGroup(const SearchResultPtr& base, const std::string& token, double matchRelevance, int dupe);

	/** The id in the API: the hash of a file, or a hash of the name of a directory. */
	const std::string& getToken() const noexcept { return token; }
	bool isDirectory() const noexcept { return directory; }
	int getDupe() const noexcept { return dupe; }

	bool hasUser(const UserPtr& user) const;
	/** False when the user has a result in the group already. */
	bool addChild(const SearchResultPtr& result);
	std::vector<SearchResultPtr> getChildren() const;

	/** The path as ADC has it: "/" separated, a directory's with a "/" at the end. */
	const std::string& getAdcPath() const noexcept { return adcPath; }
	/** The name the most users have for it. */
	std::string getName() const;
	int64_t getSize() const noexcept { return size; }
	const TTHValue& getTTH() const noexcept { return tth; }
	HintedUser getBaseUser() const;
	std::string getBaseIp() const;

	int getHits() const;
	void getSlots(int& free, int& total) const;
	double getTotalRelevance() const;
	double getMatchRelevance() const noexcept { return matchRelevance; }

	static std::string toAdcPath(const std::string& path, bool directory);
	static std::string nameOf(const std::string& adcPath);

private:
	const std::string token;
	const bool directory;
	const int dupe;
	const double matchRelevance;
	const std::string adcPath;
	const int64_t size;
	const TTHValue tth;

	mutable std::mutex mutex;
	std::vector<SearchResultPtr> children;
};

class SearchInstance;

class SearchInstanceListener {
public:
	virtual ~SearchInstanceListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> GroupAdded;
	typedef X<1> ChildAdded;
	typedef X<2> UserResult;
	typedef X<3> Reset;
	typedef X<4> HubSearchQueued;
	typedef X<5> HubSearchSent;

	virtual void on(GroupAdded, const SearchResultGroup::Ptr&) noexcept { }
	virtual void on(ChildAdded, const SearchResultGroup::Ptr&, const SearchResultPtr&) noexcept { }
	virtual void on(UserResult, const SearchResultPtr&, const SearchResultGroup::Ptr&) noexcept { }
	virtual void on(Reset) noexcept { }
	/** (search id, milliseconds until it is sent, hubs) */
	virtual void on(HubSearchQueued, const std::string&, uint64_t, size_t) noexcept { }
	/** (search id, hubs it went to) */
	virtual void on(HubSearchSent, const std::string&, int) noexcept { }
};

/** A search a client has open: the query it sent last and what came back. */
class SearchInstance : public Speaker<SearchInstanceListener> {
public:
	typedef std::shared_ptr<SearchInstance> Ptr;

	/** @param dupeFinder tells what a result is a dupe of (a SearchDupe) */
	SearchInstance(uint32_t token, const std::string& owner, uint64_t expirationTick, std::function<int (const SearchResultPtr&)> dupeFinder);

	uint32_t getToken() const noexcept { return token; }
	const std::string& getOwner() const noexcept { return owner; }
	/** Milliseconds left, or nothing for an instance that doesn't expire. */
	std::optional<int64_t> getTimeToExpiration() const noexcept;
	bool isExpired() const noexcept;

	std::string getCurrentSearchToken() const;
	std::optional<SearchQueryInfo> getCurrentQuery() const;
	uint64_t getTimeFromLastSearch() const noexcept;
	int getResultCount() const;
	int getQueuedCount() const;
	int getSearchesSent() const;

	std::vector<SearchResultGroup::Ptr> getResults() const;
	/** Best matches first. */
	std::vector<SearchResultGroup::Ptr> getResultsByRelevance() const;
	SearchResultGroup::Ptr getResult(const std::string& token) const;

	/** What a search that is about to be sent looks like to the instance, which forgets the old results. */
	struct Search {
		std::string token;
		SearchQueryInfo query;
		/** What the filter matches. */
		std::vector<std::string> terms;
		std::optional<TTHValue> tth;
		bool directoryOnly = false;
		bool filesOnly = false;
		std::vector<std::string> extensions;
	};
	void reset(const Search& search, const std::set<std::string>& hubUrls);

	/** Whether the result is one of the current search (a result the instance would show); the query is not checked. */
	bool isResultOfSearch(const SearchResultPtr& result) const;

	/** Offer a result from the network. */
	void onResult(const SearchResultPtr& result);

	void onQueued(const std::string& searchToken, uint64_t queueTime, size_t count);
	void onSent(const std::string& searchToken, int sent);

private:
	const uint32_t token;
	const std::string owner;
	const uint64_t expirationTick;
	const std::function<int (const SearchResultPtr&)> dupeFinder;

	mutable std::mutex mutex;
	std::shared_ptr<const Search> current;
	std::map<std::string, SearchResultGroup::Ptr> results;
	std::set<std::string> queuedHubs;
	int searchesSent = 0;
	std::atomic<time_t> lastSearchTime { 0 };
};

class SearchServiceListener {
public:
	virtual ~SearchServiceListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> InstanceCreated;
	typedef X<1> InstanceRemoved;
	typedef X<2> TypesChanged;

	virtual void on(InstanceCreated, const SearchInstance::Ptr&) noexcept { }
	virtual void on(InstanceRemoved, const SearchInstance::Ptr&) noexcept { }
	virtual void on(TypesChanged) noexcept { }
};

/**
 * The searches of the web clients: instances, the results the network sends them and the queue that
 * spaces their searches out (the client sends one search every five seconds).
 */
class SearchService : public Speaker<SearchServiceListener>, private SearchManagerListener, private SettingsManagerListener
{
public:
	explicit SearchService(WebServerManager* server);
	~SearchService();

	void start();
	void stop();

	SearchInstance::Ptr createInstance(const std::string& owner, uint64_t expirationMinutes);
	bool removeInstance(uint32_t token);
	SearchInstance::Ptr findInstance(uint32_t token) const;
	std::vector<SearchInstance::Ptr> getInstances() const;
	/** Remove the instances of an owner (the id itself, or the id with a ":suffix"). */
	void removeOwned(const std::string& ownerPrefix);

	struct QueueResult {
		uint64_t queueTime = 0;
		size_t queuedCount = 0;
		std::string error;
	};
	/**
	 * Start a search in the hubs that are connected (of the ones named, or all when none are).
	 * @throws RequestException for a query that makes no sense
	 */
	QueueResult hubSearch(const SearchInstance::Ptr& instance, const SearchQueryInfo& query, const std::vector<std::string>& hubUrls);

	/** How many searches wait to be sent. */
	size_t getQueueSize() const;
	/** Milliseconds until the instance's search is sent; 0 when none waits. */
	uint64_t getQueueTime(const SearchInstance* instance) const;

	/** The default types by their API names and the custom types by their ids (ids of types are names in this client). */
	static std::string parseSearchTypeId(const std::string& id);
	static std::string serializeSearchTypeId(const std::string& name);

private:
	struct Pending {
		SearchInstance::Ptr instance;
		std::string token;
		StringList hubs;
		std::string text;
		int64_t size = 0;
		SearchManager::TypeModes typeMode = SearchManager::TYPE_ANY;
		SearchManager::SizeModes sizeMode = SearchManager::SIZE_DONTCARE;
		StringList extensions;
	};

	SearchInstance::Ptr createInstanceUnsafe(const std::string& owner, uint64_t expirationMinutes);
	void cancelPending(const SearchInstance* instance);
	void pump();
	/** Ask the clients that take part in the hook, then show the result in the searches. */
	void handleResult(const SearchResultPtr& result);

	// SearchManagerListener
	void on(SearchManagerListener::SR, const SearchResultPtr& result) noexcept override;
	/** Once a second: send the searches that are due and remove the instances that expired. */
	void tick();
	// SettingsManagerListener
	void on(SettingsManagerListener::SearchTypesChanged) noexcept override;

	WebServerManager* const server;
	std::atomic<bool> running { false };
	std::shared_ptr<Timer> timer;
	/** The results are handled here, in order, while a hook is asked about them. */
	std::shared_ptr<OrderedTasks> resultTasks;

	mutable std::mutex mutex;
	std::map<uint32_t, SearchInstance::Ptr> instances;
	std::deque<Pending> pending;
	/** Held while a search is handed to the client, so searches go out in order. */
	std::mutex sendMutex;
	std::atomic<uint32_t> nextInstance { 1 };
};

}
}

#endif
