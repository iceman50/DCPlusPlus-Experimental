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
#include <dcpp/web/modules/SearchService.h>

#include <dcpp/web/api/ViewTasks.h>

#include <dcpp/hash/value/Encoder.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/StringTokenizer.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/WebServerSettings.h>
#include <dcpp/web/api/Json.h>
#include <dcpp/web/modules/HubService.h>
#include <dcpp/web/modules/SearchApi.h>
#include <dcpp/web/modules/QueueService.h>
#include <dcpp/web/server/Timer.h>

#include <algorithm>
#include <ctime>

namespace dcpp {
namespace web {

namespace {

const std::string INCOMING_RESULT_HOOK = "search_incoming_user_result_hook";

/** The searches waiting to be sent, at most; more than this and a client is asked to wait. */
const size_t MAX_PENDING_SEARCHES = 50;

bool isTTHText(const std::string& s) {
	return s.size() == 39 && Encoder::isBase32(s.c_str());
}

std::string hashOf(const std::string& text) {
	TigerHash hash;
	hash.update(text.data(), text.size());
	return TTHValue(hash.finalize()).toBase32();
}

std::vector<std::string> splitWords(const std::string& text) {
	std::vector<std::string> ret;
	std::string cur;
	for(char c: text) {
		if(c == ' ' || c == '\t') {
			if(!cur.empty()) {
				ret.push_back(cur);
				cur.clear();
			}
		} else {
			cur += c;
		}
	}
	if(!cur.empty()) {
		ret.push_back(cur);
	}
	return ret;
}

std::string extensionOf(const std::string& name) {
	const auto dot = name.rfind('.');
	return dot == std::string::npos ? std::string() : Text::toLower(name.substr(dot + 1));
}

std::string stripDot(const std::string& ext) {
	return Text::toLower(!ext.empty() && ext[0] == '.' ? ext.substr(1) : ext);
}

bool sameHub(const std::string& a, const std::string& b) {
	return Util::stricmp(a, b) == 0;
}

}

// ---- SearchResultGroup ---------------------------------------------------------------------------

std::string SearchResultGroup::toAdcPath(const std::string& path, bool directory) {
	std::string ret = path;
	std::replace(ret.begin(), ret.end(), '\\', '/');
	if(ret.empty() || ret[0] != '/') {
		ret.insert(ret.begin(), '/');
	}
	if(directory && ret.back() != '/') {
		ret += '/';
	}
	return ret;
}

std::string SearchResultGroup::nameOf(const std::string& adcPath) {
	auto path = adcPath;
	while(path.size() > 1 && path.back() == '/') {
		path.pop_back();
	}
	const auto slash = path.rfind('/');
	return slash == std::string::npos ? path : path.substr(slash + 1);
}

SearchResultGroup::SearchResultGroup(const SearchResultPtr& base, const std::string& token, double matchRelevance, int dupe) :
	token(token), directory(base->getType() == SearchResult::TYPE_DIRECTORY), dupe(dupe), matchRelevance(matchRelevance),
	adcPath(toAdcPath(base->getFile(), base->getType() == SearchResult::TYPE_DIRECTORY)),
	size(base->getSize()), tth(base->getTTH())
{
	children.push_back(base);
}

bool SearchResultGroup::hasUser(const UserPtr& user) const {
	std::lock_guard<std::mutex> l(mutex);
	return std::any_of(children.begin(), children.end(), [&](const SearchResultPtr& r) { return r->getUser().user == user; });
}

bool SearchResultGroup::addChild(const SearchResultPtr& result) {
	std::lock_guard<std::mutex> l(mutex);
	// The same user can reach us through more than one hub.
	for(const auto& c: children) {
		if(c->getUser().user == result->getUser().user) {
			return false;
		}
	}

	children.push_back(result);
	return true;
}

std::vector<SearchResultPtr> SearchResultGroup::getChildren() const {
	std::lock_guard<std::mutex> l(mutex);
	return children;
}

std::string SearchResultGroup::getName() const {
	std::map<std::string, int> counts;
	std::string first;
	{
		std::lock_guard<std::mutex> l(mutex);
		for(const auto& c: children) {
			const auto name = nameOf(toAdcPath(c->getFile(), directory));
			if(first.empty()) {
				first = name;
			}
			++counts[name];
		}
	}

	// The name most users have, unless several have the same number of users.
	int best = 0, ties = 0;
	std::string bestName;
	for(const auto& c: counts) {
		if(c.second > best) {
			best = c.second;
			bestName = c.first;
			ties = 1;
		} else if(c.second == best) {
			++ties;
		}
	}

	return ties == 1 ? bestName : first;
}

HintedUser SearchResultGroup::getBaseUser() const {
	std::lock_guard<std::mutex> l(mutex);
	return children.front()->getUser();
}

std::string SearchResultGroup::getBaseIp() const {
	std::lock_guard<std::mutex> l(mutex);
	return children.front()->getIP();
}

int SearchResultGroup::getHits() const {
	std::lock_guard<std::mutex> l(mutex);
	return static_cast<int>(children.size());
}

void SearchResultGroup::getSlots(int& free, int& total) const {
	free = 0;
	total = 0;
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& c: children) {
		free += c->getFreeSlots();
		total += c->getSlots();
	}
}

double SearchResultGroup::getTotalRelevance() const {
	// More users that have it count for a little; how well the name matches counts most.
	return getHits() * 0.05 + matchRelevance;
}

// ---- SearchInstance ------------------------------------------------------------------------------

SearchInstance::SearchInstance(uint32_t token, const std::string& owner, uint64_t expirationTick, std::function<int (const SearchResultPtr&)> dupeFinder) :
	token(token), owner(owner), expirationTick(expirationTick), dupeFinder(std::move(dupeFinder)) { }

std::optional<int64_t> SearchInstance::getTimeToExpiration() const noexcept {
	if(expirationTick == 0) {
		return std::nullopt;
	}

	return (std::max)(static_cast<int64_t>(expirationTick) - static_cast<int64_t>(GET_TICK()), static_cast<int64_t>(0));
}

bool SearchInstance::isExpired() const noexcept {
	auto left = getTimeToExpiration();
	return left && *left <= 0;
}

std::string SearchInstance::getCurrentSearchToken() const {
	std::lock_guard<std::mutex> l(mutex);
	return current ? current->token : std::string();
}

std::optional<SearchQueryInfo> SearchInstance::getCurrentQuery() const {
	std::lock_guard<std::mutex> l(mutex);
	if(!current) {
		return std::nullopt;
	}
	return current->query;
}

uint64_t SearchInstance::getTimeFromLastSearch() const noexcept {
	const auto last = lastSearchTime.load();
	if(last == 0) {
		return 0;
	}
	return static_cast<uint64_t>((std::max)(static_cast<time_t>(0), GET_TIME() - last));
}

int SearchInstance::getResultCount() const {
	std::lock_guard<std::mutex> l(mutex);
	return static_cast<int>(results.size());
}

int SearchInstance::getQueuedCount() const {
	std::lock_guard<std::mutex> l(mutex);
	return static_cast<int>(queuedHubs.size());
}

int SearchInstance::getSearchesSent() const {
	std::lock_guard<std::mutex> l(mutex);
	return searchesSent;
}

std::vector<SearchResultGroup::Ptr> SearchInstance::getResults() const {
	std::vector<SearchResultGroup::Ptr> ret;
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& r: results) {
		ret.push_back(r.second);
	}
	return ret;
}

std::vector<SearchResultGroup::Ptr> SearchInstance::getResultsByRelevance() const {
	auto ret = getResults();
	// Relevance changes as more results arrive.
	sortLiveItems(ret, [](const SearchResultGroup::Ptr& a, const SearchResultGroup::Ptr& b) {
		return a->getTotalRelevance() > b->getTotalRelevance();
	});
	return ret;
}

SearchResultGroup::Ptr SearchInstance::getResult(const std::string& resultToken) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = results.find(resultToken);
	return i == results.end() ? nullptr : i->second;
}

void SearchInstance::reset(const Search& search, const std::set<std::string>& hubUrls) {
	{
		std::lock_guard<std::mutex> l(mutex);
		current = std::make_shared<const Search>(search);
		results.clear();
		queuedHubs = hubUrls;
		searchesSent = 0;
	}

	fire(SearchInstanceListener::Reset());
}

void SearchInstance::onQueued(const std::string& searchToken, uint64_t queueTime, size_t count) {
	fire(SearchInstanceListener::HubSearchQueued(), searchToken, queueTime, count);
}

void SearchInstance::onSent(const std::string& searchToken, int sent) {
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!current || current->token != searchToken) {
			// A newer search replaced this one.
			return;
		}

		queuedHubs.clear();
		searchesSent = sent;
	}

	lastSearchTime = GET_TIME();
	fire(SearchInstanceListener::HubSearchSent(), searchToken, sent);
}

bool SearchInstance::isResultOfSearch(const SearchResultPtr& r) const {
	std::shared_ptr<const Search> s;
	{
		std::lock_guard<std::mutex> l(mutex);
		s = current;
	}

	// NMDC results have no token; the rest have to be from this search.
	return s && (r->getToken().empty() || r->getToken() == s->token);
}

void SearchInstance::onResult(const SearchResultPtr& r) {
	std::shared_ptr<const Search> s;
	{
		std::lock_guard<std::mutex> l(mutex);
		s = current;
	}

	if(!s) {
		return;
	}

	// NMDC results have no token; the rest have to be from this search.
	if(!r->getToken().empty() && r->getToken() != s->token) {
		return;
	}

	const bool isDirectory = r->getType() == SearchResult::TYPE_DIRECTORY;
	const auto adcPath = SearchResultGroup::toAdcPath(r->getFile(), isDirectory);
	const auto name = SearchResultGroup::nameOf(adcPath);

	double relevance = 1;
	if(s->tth) {
		if(isDirectory || r->getTTH() != *s->tth) {
			return;
		}
	} else {
		if((s->directoryOnly && !isDirectory) || (s->filesOnly && isDirectory)) {
			return;
		}

		for(const auto& t: s->terms) {
			if(Util::findSubString(r->getFile(), t) == std::string::npos) {
				return;
			}
		}

		for(const auto& e: s->query.excluded) {
			if(!e.empty() && Util::findSubString(r->getFile(), e) != std::string::npos) {
				return;
			}
		}

		if(!isDirectory) {
			if(s->query.minSize && r->getSize() < *s->query.minSize) {
				return;
			}
			if(s->query.maxSize && r->getSize() > *s->query.maxSize) {
				return;
			}

			if(!s->extensions.empty()) {
				const auto ext = extensionOf(name);
				if(std::find(s->extensions.begin(), s->extensions.end(), ext) == s->extensions.end()) {
					return;
				}
			}
		}

		// How much of the name the words cover; a name that is the pattern is the best match.
		if(!s->terms.empty() && !name.empty()) {
			size_t covered = 0;
			for(const auto& t: s->terms) {
				covered += t.size();
			}
			relevance = (std::min)(1.0, static_cast<double>(covered) / static_cast<double>(name.size()));
			if(Text::toLower(name) == Text::toLower(s->query.pattern)) {
				relevance += 1;
			}
		}
	}

	// The key that makes results the same: a file's hash, or the name of a directory.
	std::string key;
	if(isDirectory) {
		key = hashOf(Text::toLower(name));
	} else if(r->getTTH() == TTHValue()) {
		key = hashOf(Text::toLower(adcPath) + ":" + std::to_string(r->getSize()));
	} else {
		key = r->getTTH().toBase32();
	}

	SearchResultGroup::Ptr parent;
	bool created = false;
	{
		std::lock_guard<std::mutex> l(mutex);
		if(current != s) {
			// The search was replaced while the result was checked.
			return;
		}

		auto i = results.find(key);
		if(i == results.end()) {
			parent = std::make_shared<SearchResultGroup>(r, key, relevance, dupeFinder ? dupeFinder(r) : SEARCH_DUPE_NONE);
			results.emplace(key, parent);
			created = true;
		} else {
			parent = i->second;
		}
	}

	if(created) {
		fire(SearchInstanceListener::GroupAdded(), parent);
	} else {
		if(!parent->addChild(r)) {
			return;
		}

		fire(SearchInstanceListener::ChildAdded(), parent, r);
	}

	fire(SearchInstanceListener::UserResult(), r, parent);
}

// ---- SearchService -------------------------------------------------------------------------------

SearchService::SearchService(WebServerManager* server) : server(server),
	resultTasks(std::make_shared<OrderedTasks>([server](std::function<void ()> f) { return server->addAsyncTask(std::move(f)); }, 5000))
{
}

SearchService::~SearchService() {
	stop();
}

void SearchService::start() {
	if(running.exchange(true)) {
		return;
	}

	if(auto sm = SearchManager::getInstance()) {
		sm->addListener(this);
	}
	if(auto settings = SettingsManager::getInstance()) {
		settings->addListener(this);
	}

	timer = server->createTimer([this] { tick(); }, 1000);
	timer->start(false);
}

void SearchService::stop() {
	if(!running.exchange(false)) {
		return;
	}

	if(timer) {
		timer->stop(true);
		timer.reset();
	}

	if(auto settings = SettingsManager::getInstance()) {
		settings->removeListener(this);
	}
	if(auto sm = SearchManager::getInstance()) {
		sm->removeListener(this);
	}

	std::lock_guard<std::mutex> l(mutex);
	pending.clear();
	instances.clear();
}

SearchInstance::Ptr SearchService::createInstance(const std::string& owner, uint64_t expirationMinutes) {
	auto instance = std::make_shared<SearchInstance>(nextInstance++, owner,
		expirationMinutes > 0 ? GET_TICK() + expirationMinutes * 60 * 1000 : 0,
		[this](const SearchResultPtr& r) -> int {
			if(r->getType() != SearchResult::TYPE_FILE) {
				// Finding where a directory is shared means walking the whole share.
				return SEARCH_DUPE_NONE;
			}

			bool inShare = false;
			if(auto sm = ShareManager::getInstance()) {
				inShare = sm->isTTHShared(r->getTTH());
			}

			const bool inQueue = !server->getQueue().findFiles(r->getTTH()).empty();
			if(inShare && inQueue) {
				return SEARCH_DUPE_SHARE_QUEUE;
			}
			return inShare ? SEARCH_DUPE_SHARE_FULL : (inQueue ? SEARCH_DUPE_QUEUE_FULL : SEARCH_DUPE_NONE);
		});

	{
		std::lock_guard<std::mutex> l(mutex);
		instances.emplace(instance->getToken(), instance);
	}

	fire(SearchServiceListener::InstanceCreated(), instance);
	return instance;
}

bool SearchService::removeInstance(uint32_t token) {
	SearchInstance::Ptr instance;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = instances.find(token);
		if(i == instances.end()) {
			return false;
		}

		instance = i->second;
		instances.erase(i);
	}

	cancelPending(instance.get());
	fire(SearchServiceListener::InstanceRemoved(), instance);
	return true;
}

SearchInstance::Ptr SearchService::findInstance(uint32_t token) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = instances.find(token);
	return i == instances.end() ? nullptr : i->second;
}

std::vector<SearchInstance::Ptr> SearchService::getInstances() const {
	std::vector<SearchInstance::Ptr> ret;
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& i: instances) {
		ret.push_back(i.second);
	}
	return ret;
}

void SearchService::removeOwned(const std::string& ownerPrefix) {
	for(const auto& i: getInstances()) {
		const auto& owner = i->getOwner();
		// The owner itself or what it made up with a suffix: "session:1" and "session:1:x", but not "session:12".
		if(owner == ownerPrefix || owner.compare(0, ownerPrefix.size() + 1, ownerPrefix + ":") == 0) {
			removeInstance(i->getToken());
		}
	}
}

size_t SearchService::getQueueSize() const {
	std::lock_guard<std::mutex> l(mutex);
	return pending.size();
}

uint64_t SearchService::getQueueTime(const SearchInstance* instance) const {
	std::lock_guard<std::mutex> l(mutex);
	for(size_t i = 0; i < pending.size(); ++i) {
		if(pending[i].instance.get() == instance) {
			auto sm = SearchManager::getInstance();
			const int wait = sm ? (std::max)(0, static_cast<int>(sm->timeToSearch())) : 0;
			return static_cast<uint64_t>(i) * 5000 + static_cast<uint64_t>(wait) * 1000;
		}
	}
	return 0;
}

void SearchService::cancelPending(const SearchInstance* instance) {
	std::lock_guard<std::mutex> l(mutex);
	pending.erase(std::remove_if(pending.begin(), pending.end(), [&](const Pending& p) { return p.instance.get() == instance; }), pending.end());
}

std::string SearchService::parseSearchTypeId(const std::string& id) {
	static const std::map<std::string, std::string> ids = {
		{ "any", "0" }, { "audio", "1" }, { "compressed", "2" }, { "document", "3" }, { "executable", "4" },
		{ "picture", "5" }, { "video", "6" }, { "directory", "7" }, { "tth", "8" }, { "file", "9" }
	};

	auto i = ids.find(id);
	return i == ids.end() ? id : i->second;
}

std::string SearchService::serializeSearchTypeId(const std::string& name) {
	static const char* const names[] = { "any", "audio", "compressed", "document", "executable", "picture", "video", "directory", "tth", "file" };
	if(name.size() == 1 && name[0] >= '0' && name[0] <= '9') {
		return names[name[0] - '0'];
	}
	return name;
}

SearchService::QueueResult SearchService::hubSearch(const SearchInstance::Ptr& instance, const SearchQueryInfo& query, const std::vector<std::string>& hubUrls) {
	SearchInstance::Search search;
	search.query = query;
	search.token = std::to_string(Util::rand());

	// What to look for: words to find, and words to leave out ("-word" in the pattern, as in the search window).
	std::string text;
	std::vector<std::string> excluded = query.excluded;
	for(const auto& w: splitWords(query.pattern)) {
		if(w[0] == '-' && w.size() > 1) {
			excluded.push_back(w.substr(1));
		} else {
			search.terms.push_back(w);
			text += (text.empty() ? "" : " ") + w;
		}
	}
	search.query.excluded = excluded;

	Pending p;
	p.token = search.token;
	p.instance = instance;
	p.text = text;

	std::string type = parseSearchTypeId(query.fileType.empty() ? "any" : query.fileType);
	if(type == "0" && isTTHText(query.pattern)) {
		type = "8";
	}

	StringList extensions;
	if(type == "7") {
		p.typeMode = SearchManager::TYPE_DIRECTORY;
		search.directoryOnly = true;
	} else if(type == "8") {
		if(!isTTHText(query.pattern)) {
			throw RequestException(status::bad_request, "The pattern isn't a valid TTH");
		}

		p.typeMode = SearchManager::TYPE_TTH;
		p.text = query.pattern;
		search.tth = TTHValue(query.pattern);
	} else if(type == "9") {
		p.typeMode = SearchManager::TYPE_ANY;
		search.filesOnly = true;
	} else if(type.size() == 1 && type[0] >= '0' && type[0] <= '6') {
		p.typeMode = static_cast<SearchManager::TypeModes>(type[0] - '0');
		if(p.typeMode != SearchManager::TYPE_ANY) {
			try {
				extensions = SettingsManager::getInstance()->getExtensions(type);
			} catch(const SearchTypeException&) { }
		}
	} else {
		// A custom type
		p.typeMode = SearchManager::TYPE_ANY;
		try {
			extensions = SettingsManager::getInstance()->getExtensions(type);
		} catch(const SearchTypeException&) {
			throw RequestException(status::bad_request, "Invalid file type");
		}
	}

	if(p.typeMode != SearchManager::TYPE_DIRECTORY && p.typeMode != SearchManager::TYPE_TTH) {
		for(const auto& e: query.extensions) {
			extensions.push_back(e);
		}

		for(const auto& e: extensions) {
			search.extensions.push_back(stripDot(e));
		}
	}

	if(!search.tth && search.terms.empty() && extensions.empty()) {
		throw RequestException(status::bad_request, "A valid pattern or file extensions must be provided");
	}

	p.extensions = extensions;

	if(!search.tth && p.typeMode != SearchManager::TYPE_DIRECTORY) {
		// Hubs know one size limit; the other is checked on the results.
		if(query.minSize) {
			p.size = *query.minSize;
			p.sizeMode = SearchManager::SIZE_ATLEAST;
		} else if(query.maxSize) {
			p.size = *query.maxSize;
			p.sizeMode = SearchManager::SIZE_ATMOST;
		}
	}

	// The hubs that are connected
	std::vector<std::string> online;
	for(const auto& hub: server->getHubService().getHubs()) {
		if(hub->getSnapshot().state == HubEntry::STATE_CONNECTED) {
			online.push_back(hub->getUrl());
		}
	}

	for(const auto& url: online) {
		if(hubUrls.empty() || std::any_of(hubUrls.begin(), hubUrls.end(), [&](const std::string& u) { return sameHub(u, url); })) {
			p.hubs.push_back(url);
		}
	}

	QueueResult result;
	if(p.hubs.empty()) {
		result.error = "No connected hubs to search in";
		return result;
	}

	{
		std::lock_guard<std::mutex> l(mutex);
		if(pending.size() >= MAX_PENDING_SEARCHES) {
			throw RequestException(status::service_unavailable, "Search queue overflow");
		}
	}

	cancelPending(instance.get());
	instance->reset(search, std::set<std::string>(p.hubs.begin(), p.hubs.end()));

	{
		std::lock_guard<std::mutex> l(mutex);
		auto sm = SearchManager::getInstance();
		const int64_t wait = sm ? (std::max)(0, static_cast<int>(sm->timeToSearch())) : 0;
		result.queueTime = static_cast<uint64_t>(pending.size()) * 5000 + static_cast<uint64_t>(wait) * 1000;
		result.queuedCount = p.hubs.size();
		pending.push_back(p);
	}

	instance->onQueued(p.token, result.queueTime, result.queuedCount);
	pump();
	return result;
}

void SearchService::pump() {
	std::lock_guard<std::mutex> send(sendMutex);
	for(;;) {
		Pending p;
		{
			std::lock_guard<std::mutex> l(mutex);
			if(pending.empty()) {
				return;
			}
			p = pending.front();
		}

		auto sm = SearchManager::getInstance();
		if(!sm || !sm->okToSearch()) {
			return;
		}

		if(!sm->search(p.hubs, p.text, p.size, p.typeMode, p.sizeMode, p.token, p.extensions)) {
			return;
		}

		{
			std::lock_guard<std::mutex> l(mutex);
			if(!pending.empty() && pending.front().token == p.token) {
				pending.pop_front();
			}
		}

		p.instance->onSent(p.token, static_cast<int>(p.hubs.size()));
	}
}

void SearchService::on(SearchManagerListener::SR, const SearchResultPtr& result) noexcept {
	// A client that takes part in the hook may keep a result waiting; the thread of the network does not wait for it.
	// While earlier results wait, the ones after them wait too (they are handled in order).
	if((server->getHooks().hasSubscribers(INCOMING_RESULT_HOOK) || !resultTasks->idle()) &&
		resultTasks->post([this, result] { handleResult(result); }))
	{
		return;
	}

	handleResult(result);
}

void SearchService::handleResult(const SearchResultPtr& result) {
	auto all = getInstances();

	// Only what a search would show is asked about; a client that rejects a result removes it from the searches.
	if(server->getHooks().hasSubscribers(INCOMING_RESULT_HOOK) &&
		std::any_of(all.begin(), all.end(), [&](const SearchInstance::Ptr& i) { return i->isResultOfSearch(result); }))
	{
		const auto outcome = server->getHooks().fire(INCOMING_RESULT_HOOK,
			static_cast<int>(server->getSettings().get(WebServerSettings::SEARCH_INCOMING_USER_RESULT_HOOK_TIMEOUT).num()),
			SearchSessionApi::serializeSearchResult(result));
		if(outcome.rejected) {
			return;
		}
	}

	for(const auto& i: all) {
		i->onResult(result);
	}
}

void SearchService::tick() {
	if(!running) {
		return;
	}

	pump();

	for(const auto& i: getInstances()) {
		if(i->isExpired()) {
			removeInstance(i->getToken());
		}
	}
}

void SearchService::on(SettingsManagerListener::SearchTypesChanged) noexcept {
	fire(SearchServiceListener::TypesChanged());
}

}
}
