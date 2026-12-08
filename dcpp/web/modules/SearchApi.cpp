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

#include "stdinc.h"
#include <dcpp/web/modules/SearchApi.h>

#include <dcpp/core/geo/GeoManager.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/queue/QueueManager.h>
#include <dcpp/search/SearchManager.h>
#include <dcpp/user/OnlineUser.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/Serializer.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/DownloadUtils.h>
#include <dcpp/web/modules/FileTypeUtils.h>
#include <dcpp/web/modules/HubApi.h>
#include <dcpp/web/modules/HubUser.h>
#include <dcpp/web/modules/UserUtils.h>

#include <algorithm>
#include <functional>

namespace dcpp {
namespace web {

using namespace DownloadUtils;

namespace {

const int DEFAULT_INSTANCE_EXPIRATION_MINUTES = 30;
/** How many of the users that have a result a download uses as sources. */
const size_t MAX_DOWNLOAD_SOURCES = 5;

const char* dupeId(int dupe) {
	switch(dupe) {
	case SEARCH_DUPE_SHARE_FULL: return "share_full";
	case SEARCH_DUPE_QUEUE_FULL: return "queue_full";
	case SEARCH_DUPE_SHARE_QUEUE: return "share_queue";
	case SEARCH_DUPE_SHARE_PARTIAL: return "share_partial";
	}
	return "";
}

std::string nicksOf(const HintedUser& user) {
	if(!user.user) {
		return std::string();
	}
	return UserUtils::joinList(ClientManager::getInstance()->getNicks(user.user->getCID()));
}

template<class T>
int compareValues(const T& a, const T& b) {
	return a < b ? -1 : (a > b ? 1 : 0);
}

std::string extensionOf(const std::string& path) {
	const auto name = SearchResultGroup::nameOf(path);
	const auto dot = name.rfind('.');
	return dot == std::string::npos ? std::string() : name.substr(dot);
}

std::string formatSlots(int free, int total) {
	return std::to_string(free) + "/" + std::to_string(total);
}

json serializeSlots(int free, int total) {
	return { { "str", formatSlots(free, total) }, { "free", free }, { "total", total } };
}

}

// ---- SearchUtils ---------------------------------------------------------------------------------

const PropertyList SearchUtils::properties = {
	{ PROP_NAME, "name", TYPE_TEXT, SERIALIZE_TEXT, SORT_CUSTOM },
	{ PROP_RELEVANCE, "relevance", TYPE_NUMERIC_OTHER, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_HITS, "hits", TYPE_NUMERIC_OTHER, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_USERS, "users", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_TYPE, "type", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_SIZE, "size", TYPE_SIZE, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_DATE, "time", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_PATH, "path", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_CONNECTION, "connection", TYPE_SPEED, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_SLOTS, "slots", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_TTH, "tth", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_DUPE, "dupe", TYPE_NUMERIC_OTHER, SERIALIZE_CUSTOM, SORT_NUMERIC }
};

const PropertyItemHandler<SearchResultGroup::Ptr> SearchUtils::propertyHandler = {
	properties,
	SearchUtils::getStringInfo, SearchUtils::getNumericInfo, SearchUtils::compareItems, SearchUtils::serializeProperty
};

json SearchUtils::serializeFileDupe(int dupe, const TTHValue& tth) {
	if(dupe == SEARCH_DUPE_NONE) {
		return json();
	}

	auto paths = json::array();
	if(auto sm = ShareManager::getInstance()) {
		for(const auto& f: sm->findFiles(tth)) {
			paths.push_back(f.realPath);
		}
	}
	if(auto qm = QueueManager::getInstance()) {
		for(const auto& t: qm->getTargets(tth)) {
			paths.push_back(t);
		}
	}

	return { { "id", dupeId(dupe) }, { "paths", paths } };
}

json SearchUtils::serializeProperty(const SearchResultGroup::Ptr& item, int property) {
	switch(property) {
	case PROP_TYPE:
		return item->isDirectory() ? FileTypeUtils::serializeFolderType() : FileTypeUtils::serializeFileType(item->getAdcPath());
	case PROP_SLOTS: {
		int free, total;
		item->getSlots(free, total);
		return serializeSlots(free, total);
	}
	case PROP_USERS: {
		const auto user = item->getBaseUser();
		return { { "count", item->getHits() }, { "user", UserUtils::serializeHintedUser(user.user, user.hint) } };
	}
	case PROP_DUPE:
		return item->isDirectory() ? json() : serializeFileDupe(item->getDupe(), item->getTTH());
	}
	return json();
}

std::string SearchUtils::getStringInfo(const SearchResultGroup::Ptr& item, int property) {
	switch(property) {
	case PROP_NAME: return item->getName();
	case PROP_PATH: return item->getAdcPath();
	case PROP_USERS: return nicksOf(item->getBaseUser());
	case PROP_TYPE: return item->isDirectory() ? FileTypeUtils::formatFolderContent(-1, -1) : FileTypeUtils::getExtension(item->getAdcPath());
	case PROP_SLOTS: {
		int free, total;
		item->getSlots(free, total);
		return formatSlots(free, total);
	}
	case PROP_TTH: return item->isDirectory() ? std::string() : item->getTTH().toBase32();
	}
	return std::string();
}

double SearchUtils::getNumericInfo(const SearchResultGroup::Ptr& item, int property) {
	switch(property) {
	case PROP_SIZE: return static_cast<double>(item->getSize());
	case PROP_HITS: return item->getHits();
	case PROP_RELEVANCE: return item->getTotalRelevance();
	case PROP_DUPE: return item->getDupe();
	// This client's search results carry neither a date nor the user's connection speed.
	case PROP_CONNECTION:
	case PROP_DATE: return 0;
	}
	return 0;
}

int SearchUtils::compareItems(const SearchResultGroup::Ptr& a, const SearchResultGroup::Ptr& b, int property) {
	switch(property) {
	case PROP_NAME: {
		if(a->isDirectory() == b->isDirectory()) {
			return Util::stricmp(a->getName(), b->getName());
		}
		return a->isDirectory() ? -1 : 1;
	}
	case PROP_TYPE: {
		if(a->isDirectory() != b->isDirectory()) {
			// Directories go first
			return a->isDirectory() ? -1 : 1;
		}
		if(a->isDirectory()) {
			return 0;
		}
		return Util::stricmp(extensionOf(a->getAdcPath()), extensionOf(b->getAdcPath()));
	}
	case PROP_SLOTS: {
		int freeA, totalA, freeB, totalB;
		a->getSlots(freeA, totalA);
		b->getSlots(freeB, totalB);
		return freeA == freeB ? compareValues(totalA, totalB) : compareValues(freeA, freeB);
	}
	case PROP_USERS: {
		if(a->getHits() != b->getHits()) {
			return compareValues(a->getHits(), b->getHits());
		}
		return Util::stricmp(nicksOf(a->getBaseUser()), nicksOf(b->getBaseUser()));
	}
	}
	return 0;
}

// ---- SearchSessionApi ----------------------------------------------------------------------------

SearchSessionApi::SearchSessionApi(SearchApi* parent, const SearchInstance::Ptr& instance) :
	EntityModule(parent, instance->getToken()), parent(parent), instance(instance),
	searchView("search_view", this, SearchUtils::propertyHandler, [instance] { return instance->getResults(); })
{
	createSubscriptions({
		"search_user_result",
		"search_result_added",
		"search_result_updated",
		"search_hub_searches_queued",
		"search_hub_searches_sent"
	});

	handler(Access::SEARCH, METHOD_POST, { Param::exact("hub_search") }, &SearchSessionApi::handlePostHubSearch);
	handler(Access::SEARCH, METHOD_POST, { Param::exact("user_search") }, &SearchSessionApi::handlePostUserSearch);

	handler(Access::SEARCH, METHOD_GET, { Param::exact("results"), Param::number("start_pos"), Param::number("max_count") }, &SearchSessionApi::handleGetResults);
	handler(Access::SEARCH, METHOD_GET, { Param::exact("results"), Param::base32("tth_param") }, &SearchSessionApi::handleGetResult);
	handler(Access::DOWNLOAD, METHOD_POST, { Param::exact("results"), Param::base32("tth_param"), Param::exact("download") }, &SearchSessionApi::handleDownload);
	handler(Access::SEARCH, METHOD_GET, { Param::exact("results"), Param::base32("tth_param"), Param::exact("children") }, &SearchSessionApi::handleGetChildren);

	instance->addListener(this);
}

SearchSessionApi::~SearchSessionApi() {
	instance->removeListener(this);
}

json SearchSessionApi::serializeQuery(const std::optional<SearchQueryInfo>& query) {
	if(!query) {
		return json();
	}

	return {
		{ "pattern", query->pattern },
		{ "min_size", query->minSize ? json(*query->minSize) : json() },
		{ "max_size", query->maxSize ? json(*query->maxSize) : json() },
		{ "file_type", SearchService::serializeSearchTypeId(SearchService::parseSearchTypeId(query->fileType)) },
		{ "extensions", query->extensions },
		{ "excluded", query->excluded }
	};
}

json SearchSessionApi::serializeSearchResult(const SearchResultPtr& r) {
	const bool isDirectory = r->getType() == SearchResult::TYPE_DIRECTORY;
	const auto adcPath = SearchResultGroup::toAdcPath(r->getFile(), isDirectory);
	const auto user = r->getUser();

	std::string country;
	if(auto geo = GeoManager::getInstance()) {
		country = geo->getCountry(r->getIP());
	}

	const auto cid = user.user ? user.user->getCID().toBase32() : std::string();
	return {
		{ "id", static_cast<uint32_t>(std::hash<std::string>()(cid + adcPath)) },
		{ "name", SearchResultGroup::nameOf(adcPath) },
		// What this is a dupe of is only worked out for the groups.
		{ "dupe", json() },
		{ "type", isDirectory ? FileTypeUtils::serializeFolderType() : FileTypeUtils::serializeFileType(adcPath) },
		{ "path", adcPath },
		{ "tth", isDirectory ? std::string() : r->getTTH().toBase32() },
		{ "size", r->getSize() },
		{ "ip", HubUserUtils::serializeIp(r->getIP(), country) },
		{ "user", UserUtils::serializeHintedUser(user.user, user.hint) },
		{ "connection", 0 },
		{ "time", 0 },
		{ "slots", serializeSlots(r->getFreeSlots(), r->getSlots()) }
	};
}

SearchResultGroup::Ptr SearchSessionApi::getResult(ApiRequest& request) const {
	const auto& id = request.getStringParam("tth_param");
	auto result = instance->getResult(id);
	if(!result) {
		throw RequestException(status::not_found, "Result " + id + " was not found");
	}
	return result;
}

json SearchSessionApi::serializeQueueInfo(const SearchInstance::Ptr& instance, const std::string& searchToken, uint64_t queueTime, size_t count) {
	return {
		{ "queue_time", queueTime },
		{ "search_id", searchToken },
		{ "queued_count", count },
		{ "query", serializeQuery(instance->getCurrentQuery()) }
	};
}

int SearchSessionApi::handleGetResults(ApiRequest& request) {
	const auto start = request.getRangeParam("start_pos");
	const auto count = request.getRangeParam("max_count");
	// The best matches first
	request.setResponseBody(Serializer::serializeFromPosition(start, count, instance->getResultsByRelevance(), [](const SearchResultGroup::Ptr& r) {
		return Serializer::serializeItem(r, SearchUtils::propertyHandler);
	}));
	return status::ok;
}

int SearchSessionApi::handleGetResult(ApiRequest& request) {
	request.setResponseBody(Serializer::serializeItem(getResult(request), SearchUtils::propertyHandler));
	return status::ok;
}

int SearchSessionApi::handleGetChildren(ApiRequest& request) {
	auto ret = json::array();
	for(const auto& c: getResult(request)->getChildren()) {
		ret.push_back(serializeSearchResult(c));
	}

	request.setResponseBody(ret);
	return status::ok;
}

int SearchSessionApi::handlePostHubSearch(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto& q = JsonUtil::rawField("query", body, true);

	SearchQueryInfo query;
	query.pattern = JsonUtil::getOptionalFieldDefault<std::string>("pattern", q, std::string());
	query.fileType = JsonUtil::getOptionalFieldDefault<std::string>("file_type", q, "any");
	query.extensions = JsonUtil::getOptionalFieldDefault<std::vector<std::string>>("extensions", q, std::vector<std::string>());
	query.excluded = JsonUtil::getOptionalFieldDefault<std::vector<std::string>>("excluded", q, std::vector<std::string>());
	query.minSize = JsonUtil::getOptionalField<int64_t>("min_size", q);
	query.maxSize = JsonUtil::getOptionalField<int64_t>("max_size", q);

	// Hubs to search in: all of the connected ones when none are named
	const auto hubUrls = JsonUtil::getOptionalFieldDefault<std::vector<std::string>>("hub_urls", body, std::vector<std::string>());

	// Not "this": the search, and this part of the module with it, may expire before the work runs.
	return answerFromCore(request, [keep = request.getSession(), service = &parent->getService(), instance = instance, query, hubUrls]() -> json {
		auto result = service->hubSearch(instance, query, hubUrls);
		if(!result.error.empty()) {
			throw RequestException(status::bad_request, result.error);
		}

		return serializeQueueInfo(instance, instance->getCurrentSearchToken(), result.queueTime, result.queuedCount);
	});
}

int SearchSessionApi::handlePostUserSearch(ApiRequest& request) {
	// Direct searches in one user's files need the ADC search commands that this client has no support for.
	request.setResponseErrorStr("Searching in a single user's files isn't supported by this client");
	return status::not_implemented;
}

int SearchSessionApi::handleDownload(ApiRequest& request) {
	auto group = getResult(request);
	const auto& body = request.getRequestBody();
	const auto dir = readTargetDirectory(body, request.getSession().get());
	const auto name = readTargetName(body, group->getName());
	const auto priority = readPriority(body);
	auto children = group->getChildren();
	if(children.size() > MAX_DOWNLOAD_SOURCES) {
		children.resize(MAX_DOWNLOAD_SOURCES);
	}

	return answerFromCore(request, [keep = request.getSession(), group, dir, name, priority, children]() -> json {
		auto& qm = queueManager();
		auto& queue = keep->getServer()->getQueue();
		std::string error;

		if(group->isDirectory()) {
			// The client downloads a folder into its own name in the target; a different name can't be asked for.
			const auto lastName = group->getName();
			queue.addBundleRoot(withSeparator(dir) + lastName + PATH_SEPARATOR);

			size_t started = 0;
			for(const auto& c: children) {
				try {
					qm.addDirectory(c->getFile(), c->getUser(), dir, priority >= 0 ? corePriority(priority) : QueueItem::DEFAULT);
					++started;
				} catch(const Exception& e) {
					error = e.getError();
				}
			}

			if(started == 0) {
				throw RequestException(status::bad_request, error.empty() ? "The directory couldn't be added" : error);
			}

			// The client doesn't number directory downloads.
			return { { "directory_download_ids", json::array() } };
		}

		const auto target = dir + name;
		const bool existed = queue.findFile(target) != nullptr;
		size_t added = 0;
		for(const auto& c: children) {
			try {
				qm.add(target, c->getSize(), c->getTTH(), c->getUser(), 0);
				++added;
			} catch(const Exception& e) {
				error = e.getError();
			}
		}

		if(added == 0) {
			throw RequestException(status::bad_request, error.empty() ? "The file couldn't be added" : error);
		}

		if(priority >= 0) {
			qm.setPriority(target, corePriority(priority));
		}

		auto file = queue.findFile(target);
		auto bundle = file ? queue.getBundleOf(file) : nullptr;
		if(!bundle) {
			throw RequestException(status::bad_request, "The file was not added to the queue (zero-byte files are created and not queued)");
		}

		return { { "bundle_info", { { "id", bundle->getToken() }, { "merged", existed } } } };
	});
}

// ---- Events of one search ------------------------------------------------------------------------

void SearchSessionApi::on(SearchInstanceListener::GroupAdded, const SearchResultGroup::Ptr& group) noexcept {
	parent->postToChild(instance->getToken(), [group](SearchSessionApi& c) { c.onGroupAdded(group); });
}

void SearchSessionApi::on(SearchInstanceListener::ChildAdded, const SearchResultGroup::Ptr& group, const SearchResultPtr&) noexcept {
	parent->postToChild(instance->getToken(), [group](SearchSessionApi& c) { c.onChildAdded(group); });
}

void SearchSessionApi::on(SearchInstanceListener::UserResult, const SearchResultPtr& result, const SearchResultGroup::Ptr& group) noexcept {
	parent->postToChild(instance->getToken(), [result, group](SearchSessionApi& c) { c.onUserResult(result, group); });
}

void SearchSessionApi::on(SearchInstanceListener::Reset) noexcept {
	parent->postToChild(instance->getToken(), [](SearchSessionApi& c) { c.onReset(); });
}

void SearchSessionApi::on(SearchInstanceListener::HubSearchQueued, const std::string& searchToken, uint64_t queueTime, size_t count) noexcept {
	parent->postToChild(instance->getToken(), [searchToken, queueTime, count](SearchSessionApi& c) { c.onHubSearchQueued(searchToken, queueTime, count); });
}

void SearchSessionApi::on(SearchInstanceListener::HubSearchSent, const std::string& searchToken, int sent) noexcept {
	parent->postToChild(instance->getToken(), [searchToken, sent](SearchSessionApi& c) { c.onHubSearchSent(searchToken, sent); });
}

void SearchSessionApi::onGroupAdded(const SearchResultGroup::Ptr& group) {
	searchView.onItemAdded(group);
	maybeSend("search_result_added", [&] {
		return json({
			{ "search_id", instance->getCurrentSearchToken() },
			{ "result", Serializer::serializeItem(group, SearchUtils::propertyHandler) }
		});
	});
}

void SearchSessionApi::onChildAdded(const SearchResultGroup::Ptr& group) {
	searchView.onItemUpdated(group, {
		SearchUtils::PROP_RELEVANCE, SearchUtils::PROP_CONNECTION, SearchUtils::PROP_HITS,
		SearchUtils::PROP_SLOTS, SearchUtils::PROP_USERS, SearchUtils::PROP_DATE
	});

	maybeSend("search_result_updated", [&] {
		return json({
			{ "search_id", instance->getCurrentSearchToken() },
			{ "result", Serializer::serializeItem(group, SearchUtils::propertyHandler) }
		});
	});
}

void SearchSessionApi::onUserResult(const SearchResultPtr& result, const SearchResultGroup::Ptr& parentGroup) {
	maybeSend("search_user_result", [&] {
		return json({
			{ "search_id", instance->getCurrentSearchToken() },
			{ "parent_id", parentGroup->getToken() },
			{ "result", serializeSearchResult(result) }
		});
	});
}

void SearchSessionApi::onReset() {
	searchView.resetItems();
}

void SearchSessionApi::onHubSearchQueued(const std::string& searchToken, uint64_t queueTime, size_t count) {
	maybeSend("search_hub_searches_queued", [&] { return serializeQueueInfo(instance, searchToken, queueTime, count); });
}

void SearchSessionApi::onHubSearchSent(const std::string& searchToken, int sent) {
	maybeSend("search_hub_searches_sent", [&] {
		return json({
			{ "search_id", searchToken },
			{ "query", serializeQuery(instance->getCurrentQuery()) },
			{ "sent", sent }
		});
	});
}

// ---- SearchApi -----------------------------------------------------------------------------------

SearchApi::SearchApi(Session* s) : HookApiModule(s, Access::SEARCH, Access::SEARCH), strand(*this) {
	createHook("search_incoming_user_result_hook");
	createSubscriptions({
		"search_instance_created",
		"search_instance_removed",
		"search_types_updated",
		"search_incoming_search",
		// Of every search at once; each search offers them for itself alone too.
		"search_user_result",
		"search_result_added",
		"search_result_updated",
		"search_hub_searches_queued",
		"search_hub_searches_sent"
	});

	handler(Access::SEARCH, METHOD_POST, {}, &SearchApi::handleCreateInstance);
	handler(Access::SEARCH, METHOD_GET, {}, &SearchApi::handleGetInstances);

	handler(Access::ANY, METHOD_GET, { Param::exact("types") }, &SearchApi::handleGetTypes);
	handler(Access::ANY, METHOD_GET, { Param::exact("types"), Param::any("search_type") }, &SearchApi::handleGetType);
	handler(Access::SETTINGS_EDIT, METHOD_POST, { Param::exact("types") }, &SearchApi::handlePostType);
	handler(Access::SETTINGS_EDIT, METHOD_PATCH, { Param::exact("types"), Param::any("search_type") }, &SearchApi::handleUpdateType);
	handler(Access::SETTINGS_EDIT, METHOD_DELETE, { Param::exact("types"), Param::any("search_type") }, &SearchApi::handleRemoveType);

	handler(Access::SEARCH, METHOD_GET, { Param::number("id_param") }, &SearchApi::handleGetInstance);
	handler(Access::SEARCH, METHOD_DELETE, { Param::number("id_param") }, &SearchApi::handleDeleteInstance);
	// The rest of the path goes to the search; it checks the permissions itself.
	handler(Access::ANY, METHOD_FORWARD, { Param::number("id_param") }, &SearchApi::handleForward);

	auto& service = getService();
	service.addListener(this);
	for(const auto& i: service.getInstances()) {
		addChild(i);
	}

	if(auto sm = SearchManager::getInstance()) {
		sm->addListener(this);
	}
}

SearchApi::~SearchApi() {
	if(auto sm = SearchManager::getInstance()) {
		sm->removeListener(this);
	}
	getService().removeListener(this);

	if(session->getSessionType() != Session::TYPE_BASIC_AUTH) {
		// The searches this session made go with it.
		getService().removeOwned(createOwnerId(std::string()));
	}
}

SearchService& SearchApi::getService() const noexcept {
	return session->getServer()->getSearch();
}

std::string SearchApi::createOwnerId(const std::string& suffix) const {
	std::string ret;
	switch(session->getSessionType()) {
	case Session::TYPE_EXTENSION:
		ret = "extension:" + session->getUser()->getUserName();
		break;
	case Session::TYPE_BASIC_AUTH:
		ret = "basic_auth";
		break;
	default:
		ret = "session:" + std::to_string(session->getId());
		break;
	}

	if(!suffix.empty()) {
		ret += ":" + suffix;
	}
	return ret;
}

json SearchApi::serializeInstance(const SearchInstance::Ptr& instance, SearchService& service) {
	auto expiration = instance->getTimeToExpiration();
	return {
		{ "id", instance->getToken() },
		{ "owner", instance->getOwner() },
		{ "expires_in", expiration ? json(*expiration) : json() },
		{ "current_search_id", instance->getCurrentSearchToken() },
		{ "searches_sent_ago", instance->getTimeFromLastSearch() },
		{ "queue_time", service.getQueueTime(instance.get()) },
		{ "queued_count", instance->getQueuedCount() },
		{ "result_count", instance->getResultCount() },
		{ "query", SearchSessionApi::serializeQuery(instance->getCurrentQuery()) }
	};
}

SearchSessionApi::Ptr SearchApi::findChild(uint32_t id) const {
	std::lock_guard<std::mutex> l(childMutex);
	auto i = children.find(id);
	return i == children.end() ? nullptr : i->second;
}

SearchSessionApi::Ptr SearchApi::addChild(const SearchInstance::Ptr& instance) {
	if(auto existing = findChild(instance->getToken())) {
		return existing;
	}

	auto child = std::make_shared<SearchSessionApi>(this, instance);
	std::lock_guard<std::mutex> l(childMutex);
	return children.emplace(instance->getToken(), child).first->second;
}

void SearchApi::removeChild(uint32_t id) {
	SearchSessionApi::Ptr old;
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

SearchSessionApi::Ptr SearchApi::getChild(ApiRequest& request) {
	const auto id = static_cast<uint32_t>(request.getTokenParam("id_param"));
	auto child = findChild(id);
	if(!child) {
		// An instance that was just created may not have its child yet.
		if(auto instance = getService().findInstance(id)) {
			child = addChild(instance);
		}
	}

	if(!child) {
		throw RequestException(status::not_found, "Search instance " + request.getStringParam("id_param") + " was not found");
	}
	return child;
}

void SearchApi::postToChild(uint32_t id, std::function<void (SearchSessionApi&)> f) {
	strand.post([this, id, f = std::move(f)] {
		if(auto child = findChild(id)) {
			f(*child);
		}
	});
}

int SearchApi::handleCreateInstance(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto expiration = JsonUtil::getRangeFieldDefault<int>("expiration", body, DEFAULT_INSTANCE_EXPIRATION_MINUTES, 0);
	const auto suffix = JsonUtil::getOptionalFieldDefault<std::string>("owner_suffix", body, std::string());

	// Each keeps its results, and one that never expires stays until its owner goes.
	constexpr size_t maxInstances = 200;
	if(getService().getInstances().size() >= maxInstances) {
		request.setResponseErrorStr("There are too many searches open");
		return status::service_unavailable;
	}

	auto instance = getService().createInstance(createOwnerId(suffix), static_cast<uint64_t>(expiration));
	request.setResponseBody(serializeInstance(instance, getService()));
	return status::ok;
}

int SearchApi::handleGetInstances(ApiRequest& request) {
	auto list = json::array();
	for(const auto& i: getService().getInstances()) {
		list.push_back(serializeInstance(i, getService()));
	}

	request.setResponseBody(list);
	return status::ok;
}

int SearchApi::handleGetInstance(ApiRequest& request) {
	request.setResponseBody(serializeInstance(getChild(request)->getInstance(), getService()));
	return status::ok;
}

int SearchApi::handleDeleteInstance(ApiRequest& request) {
	auto child = getChild(request);
	getService().removeInstance(child->getInstance()->getToken());
	return status::no_content;
}

int SearchApi::handleForward(ApiRequest& request) {
	auto child = getChild(request);
	request.popParam();
	return child->handleRequest(request);
}

// ---- Events of the module -----------------------------------------------------------------------

void SearchApi::on(SearchServiceListener::InstanceCreated, const SearchInstance::Ptr& instance) noexcept {
	strand.post([this, instance] {
		addChild(instance);
		maybeSend("search_instance_created", [&] { return serializeInstance(instance, getService()); });
	});
}

void SearchApi::on(SearchServiceListener::InstanceRemoved, const SearchInstance::Ptr& instance) noexcept {
	strand.post([this, instance] {
		removeChild(instance->getToken());
		maybeSend("search_instance_removed", [&] { return serializeInstance(instance, getService()); });
	});
}

void SearchApi::on(SearchServiceListener::TypesChanged) noexcept {
	strand.post([this] {
		maybeSend("search_types_updated", [] { return json(); });
	});
}

// ---- Incoming searches -----------------------------------------------------------------------------

namespace {

/** The query of an incoming search as the API shows it. */
json makeQuery(const std::string& pattern, const std::string& fileType, int64_t minSize, int64_t maxSize,
	const StringList& extensions, const StringList& excluded)
{
	return {
		{ "pattern", pattern },
		{ "min_size", minSize >= 0 ? json(minSize) : json() },
		{ "max_size", maxSize >= 0 ? json(maxSize) : json() },
		{ "file_type", fileType },
		{ "extensions", extensions },
		{ "excluded", excluded }
	};
}

json adcQuery(const StringList& params) {
	std::string include, root, fileType = "any";
	StringList extensions, excluded;
	int64_t minSize = -1, maxSize = -1;

	for(const auto& p: params) {
		if(p.size() < 2) {
			continue;
		}

		const auto value = p.substr(2);
		const auto code = p.substr(0, 2);
		if(code == "AN") {
			include += (include.empty() ? "" : " ") + value;
		} else if(code == "NO") {
			excluded.push_back(value);
		} else if(code == "EX") {
			extensions.push_back(value);
		} else if(code == "GE") {
			minSize = Util::toInt64(value);
		} else if(code == "LE") {
			maxSize = Util::toInt64(value);
		} else if(code == "EQ") {
			minSize = maxSize = Util::toInt64(value);
		} else if(code == "TR") {
			root = value;
		} else if(code == "TY") {
			fileType = value == "1" ? "file" : (value == "2" ? "directory" : "any");
		}
	}

	if(!root.empty()) {
		return makeQuery(root, "tth", minSize, maxSize, extensions, excluded);
	}
	return makeQuery(include, fileType, minSize, maxSize, extensions, excluded);
}

json nmdcQuery(const std::string& search, int searchType, int64_t size, int fileType) {
	// The words of the search are separated with "$".
	std::string pattern = search;
	std::replace(pattern.begin(), pattern.end(), '$', ' ');

	std::string type = "any";
	if(fileType == SearchManager::TYPE_TTH) {
		type = "tth";
		if(pattern.compare(0, 4, "TTH:") == 0) {
			pattern = pattern.substr(4);
		}
	} else if(fileType == SearchManager::TYPE_DIRECTORY) {
		type = "directory";
	} else if(fileType != SearchManager::TYPE_ANY) {
		type = "file";
	}

	const int64_t minSize = searchType == SearchManager::SIZE_ATLEAST ? size : -1;
	const int64_t maxSize = searchType == SearchManager::SIZE_ATMOST ? size : -1;
	return makeQuery(pattern, type, minSize, maxSize, StringList(), StringList());
}

}

void SearchApi::on(SearchManagerListener::IncomingAdcSearch, const Client* client, const OnlineUser& user, const StringList& params, const SearchResultList& results) noexcept {
	// This runs on the thread of the hub for every search there is: only a client that listens costs anything.
	if(!subscriptionActive("search_incoming_search")) {
		return;
	}

	sendIncomingSearch(client, client->getHubUrl(), user.getUser(), adcQuery(params), results);
}

void SearchApi::on(SearchManagerListener::IncomingNmdcSearch, const Client* client, const std::string& search, int searchType, int64_t size, int fileType, const SearchResultList& results) noexcept {
	if(!subscriptionActive("search_incoming_search")) {
		return;
	}

	sendIncomingSearch(client, client->getHubUrl(), UserPtr(), nmdcQuery(search, searchType, size, fileType), results);
}

void SearchApi::sendIncomingSearch(const Client*, const std::string& hubUrl, const UserPtr& user, json query, const SearchResultList& results) {
	strand.post([this, hubUrl, user, query = std::move(query), results] {
		maybeSend("search_incoming_search", [&] {
			auto hub = session->getServer()->getHubService().findByUrl(hubUrl);
			auto list = json::array();
			for(const auto& r: results) {
				list.push_back(SearchSessionApi::serializeSearchResult(r));
			}

			return json({
				{ "hub", hub ? HubApi::serializeHub(hub) : json() },
				{ "user", user ? UserUtils::serializeHintedUser(user, hubUrl) : json() },
				{ "results", list },
				{ "query", query }
			});
		});
	});
}

// ---- Search types ----------------------------------------------------------------------------------

json SearchApi::serializeSearchType(const std::string& key, const StringList& extensions) {
	const bool isDefault = key.size() == 1 && key[0] >= '0' && key[0] <= '9';
	const std::string name = isDefault ? std::string(SearchManager::getTypeStr(key[0] - '0')) : key;
	return {
		{ "id", SearchService::serializeSearchTypeId(key) },
		{ "str", name },
		{ "name", name },
		{ "extensions", extensions },
		{ "default_type", isDefault }
	};
}

namespace {

SettingsManager& settingsManager() {
	auto sm = SettingsManager::getInstance();
	if(!sm) {
		throw RequestException(status::service_unavailable, "The settings aren't available");
	}
	return *sm;
}

std::string readTypeId(ApiRequest& request) {
	return SearchService::parseSearchTypeId(request.getStringParam("search_type"));
}

/** The type a request names. */
StringList findType(SettingsManager& settings, const std::string& key) {
	const auto& types = settings.getSearchTypes();
	auto i = types.find(key);
	if(i == types.end()) {
		throw RequestException(status::not_found, "Search type " + SearchService::serializeSearchTypeId(key) + " was not found");
	}
	return i->second;
}

}

int SearchApi::handleGetTypes(ApiRequest& request) {
	return answerFromCore(request, []() -> json {
		auto types = settingsManager().getSearchTypes();
		std::vector<std::string> keys;
		for(const auto& t: types) {
			keys.push_back(t.first);
		}

		// The default types by number first, then the others by name.
		std::sort(keys.begin(), keys.end(), [](const std::string& a, const std::string& b) {
			const bool defA = a.size() == 1 && a[0] >= '0' && a[0] <= '9';
			const bool defB = b.size() == 1 && b[0] >= '0' && b[0] <= '9';
			if(defA != defB) {
				return defA;
			}
			return defA ? a < b : Util::stricmp(a, b) < 0;
		});

		auto ret = json::array();
		for(const auto& k: keys) {
			ret.push_back(serializeSearchType(k, types[k]));
		}
		return ret;
	});
}

int SearchApi::handleGetType(ApiRequest& request) {
	const auto key = readTypeId(request);
	return answerFromCore(request, [key]() -> json {
		return serializeSearchType(key, findType(settingsManager(), key));
	});
}

int SearchApi::handlePostType(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto name = JsonUtil::getField<std::string>("name", body, false);
	const auto extensions = JsonUtil::getField<std::vector<std::string>>("extensions", body, false);
	return answerFromCore(request, [name, extensions]() -> json {
		auto& settings = settingsManager();
		try {
			settings.addSearchType(name, extensions);
		} catch(const SearchTypeException& e) {
			throw RequestException(status::bad_request, e.getError());
		}

		return serializeSearchType(name, findType(settings, name));
	});
}

int SearchApi::handleUpdateType(ApiRequest& request) {
	const auto key = readTypeId(request);
	const auto& body = request.getRequestBody();
	const auto name = JsonUtil::getOptionalField<std::string>("name", body);
	const auto extensions = JsonUtil::getOptionalField<std::vector<std::string>>("extensions", body);
	return answerFromCore(request, [key, name, extensions]() -> json {
		auto& settings = settingsManager();
		findType(settings, key);

		auto current = key;
		try {
			if(name && *name != key) {
				settings.renameSearchType(key, *name);
				current = *name;
			}

			if(extensions) {
				settings.modSearchType(current, *extensions);
			}
		} catch(const SearchTypeException& e) {
			throw RequestException(status::bad_request, e.getError());
		}

		return serializeSearchType(current, findType(settings, current));
	});
}

int SearchApi::handleRemoveType(ApiRequest& request) {
	const auto key = readTypeId(request);
	return answerFromCore(request, [key]() -> json {
		auto& settings = settingsManager();
		findType(settings, key);
		try {
			settings.delSearchType(key);
		} catch(const SearchTypeException& e) {
			throw RequestException(status::bad_request, e.getError());
		}

		return json();
	});
}

}
}
