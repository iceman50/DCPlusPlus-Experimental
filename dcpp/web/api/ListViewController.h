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

#ifndef DCPLUSPLUS_DCPP_WEB_LIST_VIEW_CONTROLLER_H
#define DCPLUSPLUS_DCPP_WEB_LIST_VIEW_CONTROLLER_H

#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/api/ApiModule.h>
#include <dcpp/web/api/PropertyFilter.h>
#include <dcpp/web/api/Serializer.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/ViewTasks.h>
#include <dcpp/web/server/Timer.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <shared_mutex>

namespace dcpp {
namespace web {

/**
 * The server side of a list in the web UI. The client asks for a window of the list (start, count),
 * a sort order and filters; the view keeps the sorted, filtered list and, every interval, sends what
 * changed in that window as "<viewName>_updated" events: items that came into view with all their
 * properties, items that changed with the properties that changed, and the counts.
 *
 * It adds these handlers to the module (all under the module's subscription permission):
 *   POST   <view>/settings           start the view or change its window, sort, pause and source filter
 *   DELETE <view>                    stop the view
 *   GET    <view>/items/<start>/<end> read items without waiting for an event
 *   POST   <view>/filter, PUT/DELETE <view>/filter/<id>   filters on top of the source filter
 *
 * An item type T is a shared pointer to an object with getToken() (its id in the API). Tell the view
 * about changes with onItemAdded, onItemRemoved and onItemUpdated (from any thread).
 */
template<class T>
class ListViewController : private SessionListener {
public:
	typedef typename PropertyItemHandler<T>::ItemList ItemList;
	typedef typename PropertyItemHandler<T>::ItemListFunction ItemListF;

	/**
	 * @param updateIntervalMs the short default suits lists that people edit; lists that change a lot and
	 *        aren't urgent should use a longer interval
	 */
	ListViewController(const std::string& viewName, SubscribableApiModule* module, const PropertyItemHandler<T>& itemHandler,
		ItemListF itemListF, uint32_t updateIntervalMs = 200) :
		apiModule(module), viewName(viewName), itemHandler(itemHandler), itemListF(std::move(itemListF)),
		timer(module->createTimer([this] { runTasks(); }, updateIntervalMs))
	{
		module->getSession()->addListener(this);

		const auto access = module->getSubscriptionAccess();
		typedef ApiModule::Param Param;
		module->addHandler(access, METHOD_POST, { Param::exact(viewName), Param::exact("filter") },
			[this](ApiRequest& r) { return handlePostFilter(r); });
		module->addHandler(access, METHOD_PUT, { Param::exact(viewName), Param::exact("filter"), Param::number("id_param") },
			[this](ApiRequest& r) { return handlePutFilter(r); });
		module->addHandler(access, METHOD_DELETE, { Param::exact(viewName), Param::exact("filter"), Param::number("id_param") },
			[this](ApiRequest& r) { return handleDeleteFilter(r); });

		module->addHandler(access, METHOD_POST, { Param::exact(viewName), Param::exact("settings") },
			[this](ApiRequest& r) { return handlePostSettings(r); });
		module->addHandler(access, METHOD_DELETE, { Param::exact(viewName) },
			[this](ApiRequest& r) { return handleReset(r); });

		module->addHandler(access, METHOD_GET, { Param::exact(viewName), Param::exact("items"), Param::number("start_pos"), Param::number("max_count") },
			[this](ApiRequest& r) { return handleGetItems(r); });
	}

	~ListViewController() override {
		apiModule->getSession()->removeListener(this);
		// Waits for a running update, which uses this object.
		timer->stop(true);
	}

	ListViewController(const ListViewController&) = delete;
	ListViewController& operator=(const ListViewController&) = delete;

	/** Stop sending updates and forget the items and the filters. */
	void stop() noexcept {
		active = false;
		timer->stop(false);

		std::unique_lock<std::shared_mutex> l(cs);
		clearUnsafe(true);
		currentValues.reset();
	}

	/** The source list changed completely: read it again. */
	void resetItems() {
		{
			std::unique_lock<std::shared_mutex> l(cs);
			clearUnsafe(false);
			currentValues.set(IntCollector::TYPE_RANGE_START, 0);
		}

		initItems();
	}

	void onItemAdded(const T& item) {
		if(!active) return;
		tasks.addItem(item);
	}

	void onItemRemoved(const T& item) {
		if(!active) return;
		tasks.removeItem(item);
	}

	void onItemUpdated(const T& item, const PropertyIdSet& updatedProperties) {
		if(!active) return;
		tasks.updateItem(item, updatedProperties);
	}

	void onItemsUpdated(const ItemList& items, const PropertyIdSet& updatedProperties) {
		if(!active) return;
		for(const auto& item: items) {
			tasks.updateItem(item, updatedProperties);
		}
	}

	void clearFilters() {
		{
			std::unique_lock<std::shared_mutex> l(cs);
			filters.clear();
		}

		onFilterUpdated();
	}

	bool isActive() const noexcept { return active; }

	bool hasSourceItem(const T& item) const noexcept {
		std::shared_lock<std::shared_mutex> l(cs);
		return sourceItems.find(item) != sourceItems.end();
	}

private:
	// ---- Filters -----------------------------------------------------------------------------------

	PropertyFilter::MatcherList getFilterMatcherList() {
		PropertyFilter::List current;
		{
			std::shared_lock<std::shared_mutex> l(cs);
			current = filters;
		}

		PropertyFilter::MatcherList ret;
		for(auto& filter: current) {
			if(!filter->empty()) {
				ret.emplace_back(filter);
			}
		}
		return ret;
	}

	PropertyFilter::List::iterator findFilter(FilterToken token) {
		return std::find_if(filters.begin(), filters.end(), [&](const PropertyFilter::Ptr& f) { return f->getId() == token; });
	}

	bool removeFilter(FilterToken token) {
		{
			std::unique_lock<std::shared_mutex> l(cs);
			auto filter = findFilter(token);
			if(filter == filters.end()) {
				return false;
			}

			filters.erase(filter);
		}

		onFilterUpdated();
		return true;
	}

	PropertyFilter::Ptr addFilter() {
		auto filter = std::make_shared<PropertyFilter>(itemHandler.properties);
		std::unique_lock<std::shared_mutex> l(cs);
		// A client that opens filters without end can't make the list of them grow without end.
		if(filters.size() >= maxFilters) {
			throw RequestException(status::bad_request, "Too many filters");
		}
		filters.push_back(filter);
		return filter;
	}

	template<typename FilterT, typename MatcherT>
	bool matchesFilter(const T& item, const MatcherT& matcher) const {
		return PropertyFilter::Matcher<FilterT>::match(matcher,
			[&item, this](int property) { return itemHandler.numberF(item, property); },
			[&item, this](int property) { return itemHandler.stringF(item, property); },
			[&item, this](int property, const StringMatch& stringMatch, double numericMatch) {
				return itemHandler.customFilterF && itemHandler.customFilterF(item, property, stringMatch, numericMatch);
			});
	}

	// Read a filter from a request body into the filter object.
	void parseFilter(const json& body, PropertyFilter& filter) {
		const auto method = JsonUtil::getRangeFieldDefault<int>("method", body, static_cast<int>(PropertyFilter::PARTIAL), PropertyFilter::PARTIAL, PropertyFilter::EXACT);
		const auto property = JsonUtil::getField<std::string>("property", body);

		// The pattern can be text or a number.
		std::string pattern;
		const auto& patternJson = JsonUtil::rawField("pattern", body, true);
		if(patternJson.is_number()) {
			char buf[64];
			snprintf(buf, sizeof(buf), "%.15g", JsonUtil::parseValue<double>("pattern", patternJson));
			pattern = buf;
		} else {
			pattern = JsonUtil::parseValue<std::string>("pattern", patternJson);
		}

		try {
			filter.prepare(pattern, method, findPropertyByName(property, itemHandler.properties));
		} catch(const std::invalid_argument& e) {
			JsonUtil::throwError("pattern", JsonException::ERROR_INVALID, e.what());
		}
	}

	void setFilterProperties(const json& body, PropertyFilter& filter) {
		parseFilter(body, filter);
		onFilterUpdated();
	}

	int handlePostFilter(ApiRequest& request) {
		const auto& body = request.getRequestBody();

		auto filter = addFilter();
		if(!body.is_null()) {
			try {
				setFilterProperties(body, *filter);
			} catch(...) {
				removeFilter(filter->getId());
				throw;
			}
		}

		request.setResponseBody({ { "id", filter->getId() } });
		return status::ok;
	}

	int handlePutFilter(ApiRequest& request) {
		PropertyFilter::Ptr filter;
		{
			std::shared_lock<std::shared_mutex> l(cs);
			auto i = findFilter(static_cast<FilterToken>(request.getTokenParam()));
			if(i == filters.end()) {
				request.setResponseErrorStr("Filter not found");
				return status::bad_request;
			}

			filter = *i;
		}

		setFilterProperties(request.getRequestBody(), *filter);
		return status::no_content;
	}

	int handleDeleteFilter(ApiRequest& request) {
		if(!removeFilter(static_cast<FilterToken>(request.getTokenParam()))) {
			request.setResponseErrorStr("Filter " + std::to_string(request.getTokenParam()) + " was not found");
			return status::bad_request;
		}

		return status::no_content;
	}

	// The filters changed: find the items that match them again.
	void onFilterUpdated() {
		auto matchers = getFilterMatcherList();

		ItemList source;
		{
			std::shared_lock<std::shared_mutex> l(cs);
			source.assign(sourceItems.begin(), sourceItems.end());
		}

		ItemList itemsNew;
		for(const auto& i: source) {
			if(matchesFilter<PropertyFilter::Ptr>(i, matchers)) {
				itemsNew.push_back(i);
			}
		}

		std::unique_lock<std::shared_mutex> l(cs);
		matchingItems.swap(itemsNew);
		itemListChanged = true;
		currentValues.set(IntCollector::TYPE_RANGE_START, 0);
	}

	// ---- Settings ----------------------------------------------------------------------------------

	int handlePostSettings(ApiRequest& request) {
		parseProperties(request.getRequestBody());
		if(!active.exchange(true)) {
			initItems();
			timer->start(true);
		}

		return status::no_content;
	}

	int handleReset(ApiRequest& request) {
		if(!active) {
			request.setResponseErrorStr("The view isn't active");
			return status::bad_request;
		}

		stop();
		return status::no_content;
	}

	void parseProperties(const json& j) {
		typename IntCollector::ValueMap updatedValues;

		if(auto start = JsonUtil::getOptionalRangeField<int>("range_start", j, false, 0)) {
			updatedValues[IntCollector::TYPE_RANGE_START] = *start;
		}

		if(auto count = JsonUtil::getOptionalRangeField<int>("max_count", j, false, 0)) {
			updatedValues[IntCollector::TYPE_MAX_COUNT] = *count;
		}

		if(auto propName = JsonUtil::getOptionalField<std::string>("sort_property", j)) {
			const auto propId = findPropertyByName(*propName, itemHandler.properties);
			if(propId == -1) {
				JsonUtil::throwError("sort_property", JsonException::ERROR_INVALID, "Invalid sort property");
			}

			updatedValues[IntCollector::TYPE_SORT_PROPERTY] = propId;
		}

		if(auto sortAscending = JsonUtil::getOptionalField<bool>("sort_ascending", j)) {
			updatedValues[IntCollector::TYPE_SORT_ASCENDING] = *sortAscending ? 1 : 0;
		}

		if(auto paused = JsonUtil::getOptionalField<bool>("paused", j)) {
			if(*paused && timer->isRunning()) {
				timer->stop(false);
			} else if(!*paused && !timer->isRunning()) {
				timer->start(true);
			}
		}

		auto sourceFilterIter = j.is_object() ? j.find("source_filter") : j.end();
		if(j.is_object() && sourceFilterIter != j.end()) {
			// The old one goes whatever the new one is.
			std::unique_ptr<PropertyFilter> newFilter(new PropertyFilter(itemHandler.properties));
			const auto& filterProps = sourceFilterIter.value();
			if(!filterProps.is_null()) {
				parseFilter(filterProps, *newFilter);
			}

			std::unique_lock<std::shared_mutex> l(cs);
			sourceFilter = std::move(newFilter);
		}

		if(!updatedValues.empty()) {
			std::unique_lock<std::shared_mutex> l(cs);
			currentValues.set(updatedValues);
		}
	}

	void on(SessionListener::SocketDisconnected) noexcept override {
		stop();
	}

	void sendJson(const json& j) {
		if(j.is_null()) {
			return;
		}

		apiModule->send(viewName + "_updated", j);
	}

	// Read the source list and apply the filters to it.
	void initItems() {
		auto matchers = getFilterMatcherList();
		auto items = itemListF();

		std::unique_lock<std::shared_mutex> l(cs);
		matchingItems = std::move(items);

		if(sourceFilter) {
			PropertyFilter::Matcher<PropertyFilter*> matcher(sourceFilter.get());
			matchingItems.erase(std::remove_if(matchingItems.begin(), matchingItems.end(), [&](const T& item) {
				return !matchesFilter<PropertyFilter*>(item, matcher);
			}), matchingItems.end());
		}

		sourceItems.clear();
		sourceItems.insert(matchingItems.begin(), matchingItems.end());

		if(!matchers.empty()) {
			matchingItems.erase(std::remove_if(matchingItems.begin(), matchingItems.end(), [&](const T& item) {
				return !matchesFilter<PropertyFilter::Ptr>(item, matchers);
			}), matchingItems.end());
		}

		itemListChanged = true;
	}

	void clearUnsafe(bool clearFilters) {
		tasks.clear();
		currentViewportItems.clear();
		matchingItems.clear();
		sourceItems.clear();
		prevTotalItemCount = -1;
		prevMatchingItemCount = -1;
		prevValues.clear();

		if(clearFilters) {
			filters.clear();
			sourceFilter.reset();
		}
	}

	// ---- Sorting -----------------------------------------------------------------------------------

	static bool itemSort(const T& t1, const T& t2, const PropertyItemHandler<T>& handler, int sortProperty, int sortAscending) {
		if(sortProperty < 0 || sortProperty >= static_cast<int>(handler.properties.size())) {
			return false;
		}

		int res = 0;
		switch(handler.properties[sortProperty].sortMethod) {
		case SORT_NUMERIC: {
			const auto a = handler.numberF(t1, sortProperty);
			const auto b = handler.numberF(t2, sortProperty);
			res = a < b ? -1 : (a > b ? 1 : 0);
			break;
		}
		case SORT_TEXT:
			res = Util::stricmp(handler.stringF(t1, sortProperty), handler.stringF(t2, sortProperty));
			break;
		case SORT_CUSTOM:
			res = handler.customSorterF(t1, t2, sortProperty);
			break;
		case SORT_NONE:
			break;
		}

		return sortAscending == 1 ? res < 0 : res > 0;
	}

	int handleGetItems(ApiRequest& request) {
		const auto start = request.getRangeParam("start_pos");
		const auto end = request.getRangeParam("max_count");

		ItemList copy;
		{
			std::shared_lock<std::shared_mutex> l(cs);
			copy = matchingItems;
		}

		request.setResponseBody(Serializer::serializeFromPosition(start, end - start, copy, [this](const T& i) {
			return Serializer::serializeItem(i, itemHandler);
		}));
		return status::ok;
	}

	bool isInList(const T& item, const ItemList& items) const noexcept {
		return std::find(items.begin(), items.end(), item) != items.end();
	}

	// ---- Updates -----------------------------------------------------------------------------------

	void runTasks() {
		typename ItemTasks<T>::TaskMap currentTasks;
		PropertyIdSet updatedProperties;
		tasks.get(currentTasks, updatedProperties);

		typename IntCollector::ValueMap updateValues;
		{
			std::unique_lock<std::shared_mutex> l(cs);
			if(!active) {
				return;
			}

			// Anything to update?
			if(currentTasks.empty() && !currentValues.hasChanged() && !itemListChanged) {
				return;
			}

			updateValues = currentValues.getAll();
		}

		const int sortAscending = updateValues[IntCollector::TYPE_SORT_ASCENDING];
		const int sortProperty = updateValues[IntCollector::TYPE_SORT_PROPERTY];

		maybeSort(updatedProperties, sortProperty, sortAscending);

		int newStart = updateValues[IntCollector::TYPE_RANGE_START];
		const int oldStart = newStart;

		json j;
		auto updatedItems = handleTasks(currentTasks, sortProperty, sortAscending, newStart);

		ItemList nextViewportItems;
		if(newStart >= 0) {
			updateViewItems(updatedItems, j, newStart, updateValues[IntCollector::TYPE_MAX_COUNT], nextViewportItems);

			const auto startOffset = newStart - oldStart;
			if(startOffset != 0) {
				j["range_offset"] = startOffset;
			}

			j["range_start"] = newStart;
		}

		{
			std::unique_lock<std::shared_mutex> l(cs);
			if(!active) {
				return;
			}

			// The window moved with the items: what the client holds is the new start.
			if(newStart != oldStart && newStart >= 0) {
				currentValues.setQuiet(IntCollector::TYPE_RANGE_START, newStart);
				updateValues[IntCollector::TYPE_RANGE_START] = newStart;
			}

			prevValues.swap(updateValues);
			currentViewportItems.swap(nextViewportItems);
		}

		// The counts are sent even when the list has no valid settings yet.
		appendItemCounts(j);
		sendJson(j);
	}

	typedef std::map<T, const PropertyIdSet&> ItemPropertyIdMap;

	ItemPropertyIdMap handleTasks(const typename ItemTasks<T>::TaskMap& taskList, int sortProperty, int sortAscending, int& rangeStart) {
		ItemPropertyIdMap updatedItems;
		for(const auto& t: taskList) {
			switch(t.second.type) {
			case ADD_ITEM:
				handleAddItemTask(t.first, sortProperty, sortAscending, rangeStart);
				break;
			case REMOVE_ITEM:
				handleRemoveItemTask(t.first, rangeStart);
				break;
			case UPDATE_ITEM:
				if(handleUpdateItemTask(t.first, sortProperty, sortAscending, rangeStart)) {
					updatedItems.emplace(t.first, t.second.updatedProperties);
				}
				break;
			}
		}

		return updatedItems;
	}

	void updateViewItems(const ItemPropertyIdMap& updatedItems, json& json_, int& newStart, int maxCount, ItemList& nextViewportItems) {
		ItemList currentItemsCopy;
		{
			std::shared_lock<std::shared_mutex> l(cs);
			if(newStart >= static_cast<int>(matchingItems.size())) {
				newStart = 0;
			}

			const auto count = std::min(static_cast<int>(matchingItems.size()) - newStart, maxCount);
			if(count > 0) {
				auto startIter = matchingItems.begin() + newStart;
				nextViewportItems.assign(startIter, startIter + count);
			}
			currentItemsCopy = currentViewportItems;
		}

		json_["items"] = json::array();

		// The items that are new in the window go with all their properties, the others with what changed.
		int pos = 0;
		for(const auto& item: nextViewportItems) {
			if(!isInList(item, currentItemsCopy)) {
				appendItemPartial(item, json_, pos, toPropertyIdSet(itemHandler.properties));
			} else {
				auto props = updatedItems.find(item);
				if(props != updatedItems.end()) {
					appendItemPartial(item, json_, pos, props->second);
				} else {
					appendItemPosition(item, json_, pos);
				}
			}

			++pos;
		}
	}

	void maybeSort(const PropertyIdSet& updatedProperties, int sortProperty, int sortAscending) {
		std::unique_lock<std::shared_mutex> l(cs);
		const bool needSort = updatedProperties.count(sortProperty) > 0 ||
			prevValues[IntCollector::TYPE_SORT_ASCENDING] != sortAscending ||
			prevValues[IntCollector::TYPE_SORT_PROPERTY] != sortProperty ||
			itemListChanged;

		itemListChanged = false;

		if(needSort && sortProperty >= 0) {
			std::stable_sort(matchingItems.begin(), matchingItems.end(), [&](const T& a, const T& b) {
				return itemSort(a, b, itemHandler, sortProperty, sortAscending);
			});
		}
	}

	void appendItemCounts(json& json_) {
		int matchingItemCount = 0, totalItemCount = 0;
		{
			std::shared_lock<std::shared_mutex> l(cs);
			matchingItemCount = static_cast<int>(matchingItems.size());
			totalItemCount = static_cast<int>(sourceItems.size());
		}

		if(matchingItemCount != prevMatchingItemCount) {
			prevMatchingItemCount = matchingItemCount;
			json_["matching_items"] = matchingItemCount;
		}

		if(totalItemCount != prevTotalItemCount) {
			prevTotalItemCount = totalItemCount;
			json_["total_items"] = totalItemCount;
		}
	}

	bool matchesSourceFilter(const T& item) {
		std::shared_lock<std::shared_mutex> l(cs);
		if(!sourceFilter) {
			return true;
		}

		PropertyFilter::Matcher<PropertyFilter*> matcher(sourceFilter.get());
		return matchesFilter<PropertyFilter*>(item, matcher);
	}

	void handleAddItemTask(const T& item, int sortProperty, int sortAscending, int& rangeStart) {
		if(!matchesSourceFilter(item)) {
			return;
		}

		const bool matches = matchesFilter<PropertyFilter::Ptr>(item, getFilterMatcherList());

		std::unique_lock<std::shared_mutex> l(cs);
		sourceItems.insert(item);
		if(matches && !isInList(item, matchingItems)) {
			addMatchingItemUnsafe(item, sortProperty, sortAscending, rangeStart);
		}
	}

	void handleRemoveItemTask(const T& item, int& rangeStart) {
		std::unique_lock<std::shared_mutex> l(cs);
		sourceItems.erase(item);
		removeMatchingItemUnsafe(item, rangeStart);
	}

	// False when the item was added or removed (or isn't in any list): then there are no changed properties to send.
	bool handleUpdateItemTask(const T& item, int sortProperty, int sortAscending, int& rangeStart) {
		if(!matchesSourceFilter(item)) {
			return false;
		}

		bool inList;
		{
			std::shared_lock<std::shared_mutex> l(cs);
			inList = isInList(item, matchingItems);

			// A late update for an item that has been removed.
			if(!inList && sourceItems.find(item) == sourceItems.end()) {
				return false;
			}
		}

		if(!matchesFilter<PropertyFilter::Ptr>(item, getFilterMatcherList())) {
			if(inList) {
				std::unique_lock<std::shared_mutex> l(cs);
				removeMatchingItemUnsafe(item, rangeStart);
			}

			return false;
		} else if(!inList) {
			std::unique_lock<std::shared_mutex> l(cs);
			addMatchingItemUnsafe(item, sortProperty, sortAscending, rangeStart);
			return false;
		}

		return true;
	}

	void addMatchingItemUnsafe(const T& item, int sortProperty, int sortAscending, int& rangeStart) {
		auto pos = std::upper_bound(matchingItems.begin(), matchingItems.end(), item, [&](const T& a, const T& b) {
			return itemSort(a, b, itemHandler, sortProperty, sortAscending);
		});

		const auto index = static_cast<int>(std::distance(matchingItems.begin(), matchingItems.insert(pos, item)));
		if(index < rangeStart) {
			// It went in above the window: the window moves down with the items it had.
			++rangeStart;
		}
	}

	void removeMatchingItemUnsafe(const T& item, int& rangeStart) {
		auto i = std::find(matchingItems.begin(), matchingItems.end(), item);
		if(i == matchingItems.end()) {
			return;
		}

		const auto index = static_cast<int>(std::distance(matchingItems.begin(), i));
		matchingItems.erase(i);

		if(rangeStart > 0 && index < rangeStart) {
			--rangeStart;
		}
	}

	// ---- JSON --------------------------------------------------------------------------------------

	void appendItemPartial(const T& item, json& json_, int pos, const PropertyIdSet& ids) {
		appendItemPosition(item, json_, pos);
		json_["items"][pos]["properties"] = Serializer::serializeProperties(item, itemHandler, ids);
	}

	static void appendItemPosition(const T& item, json& json_, int pos) {
		json_["items"][pos]["id"] = item->getToken();
	}

	class IntCollector {
	public:
		enum ValueType {
			TYPE_SORT_PROPERTY,
			TYPE_SORT_ASCENDING,
			TYPE_RANGE_START,
			TYPE_MAX_COUNT,
			TYPE_LAST
		};

		typedef std::map<ValueType, int> ValueMap;

		IntCollector() { reset(); }

		void reset() noexcept {
			for(int i = 0; i < TYPE_LAST; i++) {
				values[static_cast<ValueType>(i)] = -1;
			}
			changed = true;
		}

		void set(ValueType type, int value) noexcept {
			changed = true;
			values[type] = value;
		}

		/** Change a value that the client already knows about. */
		void setQuiet(ValueType type, int value) noexcept {
			values[type] = value;
		}

		void set(const ValueMap& map) noexcept {
			changed = true;
			for(const auto& i: map) {
				values[i.first] = i.second;
			}
		}

		ValueMap getAll() noexcept {
			changed = false;
			return values;
		}

		bool hasChanged() const noexcept { return changed; }

	private:
		bool changed = true;
		ValueMap values;
	};

	/** The most filters a view can have at once. */
	static constexpr size_t maxFilters = 100;

	SubscribableApiModule* const apiModule;
	const std::string viewName;
	const PropertyItemHandler<T>& itemHandler;
	const ItemListF itemListF;
	ItemTasks<T> tasks;
	std::shared_ptr<Timer> timer;

	std::atomic<bool> active { false };
	std::atomic<bool> itemListChanged { false };

	// Everything below is guarded by cs (except what only the update thread touches).
	mutable std::shared_mutex cs;

	/** Filters the client has added on top of the source filter. */
	PropertyFilter::List filters;
	/** Set with the view's settings. Items that don't match it are not in the view at all and not counted. */
	std::unique_ptr<PropertyFilter> sourceFilter;
	/** Every item of the view (those that pass the source filter). */
	std::set<T, std::less<T>> sourceItems;
	/** The items that pass the filters, in sort order. */
	ItemList matchingItems;
	/** The items in the window as the client has them. */
	ItemList currentViewportItems;

	IntCollector currentValues;
	typename IntCollector::ValueMap prevValues;

	// Only the update thread reads and writes these.
	int prevMatchingItemCount = -1;
	int prevTotalItemCount = -1;
};

}
}

#endif
