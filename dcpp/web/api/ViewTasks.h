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

#ifndef DCPLUSPLUS_DCPP_WEB_VIEW_TASKS_H
#define DCPLUSPLUS_DCPP_WEB_VIEW_TASKS_H

#include <dcpp/web/api/Property.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <vector>

namespace dcpp {
namespace web {

/**
 * A stable sort for items whose values can change on other threads while they are being sorted.
 * std::sort and std::stable_sort rely on the comparison staying consistent and can leave the array
 * when it doesn't; std::merge only ever stops at the ends it is given.
 */
template<class ItemT, class CompareF>
void sortLiveItems(std::vector<ItemT>& items, const CompareF& compare) {
	std::vector<ItemT> merged(items.size());
	for(size_t width = 1; width < items.size(); width *= 2) {
		for(size_t i = 0; i < items.size(); i += 2 * width) {
			const auto middle = items.begin() + std::min(i + width, items.size());
			const auto end = items.begin() + std::min(i + 2 * width, items.size());
			std::merge(items.begin() + i, middle, middle, end, merged.begin() + i, compare);
		}
		items.swap(merged);
	}
}

/** What happened to an item. A later kind replaces an earlier one, so the order matters. */
enum ViewTaskType {
	UPDATE_ITEM = 0,
	ADD_ITEM,
	REMOVE_ITEM
};

/**
 * The changes to a list since the view last sent an update, merged per item: an item that is added
 * and then updated is just added, one that is added and then removed is removed, and so on.
 */
template<class T>
class ItemTasks {
public:
	struct MergeTask {
		int type;
		PropertyIdSet updatedProperties;

		explicit MergeTask(int type, const PropertyIdSet& updatedProperties = PropertyIdSet()) :
			type(type), updatedProperties(updatedProperties) { }

		void merge(const MergeTask& other) {
			// A weaker change to an item that has a stronger one pending is ignored.
			if(type > other.type) {
				return;
			}

			if(type == other.type) {
				updatedProperties.insert(other.updatedProperties.begin(), other.updatedProperties.end());
				return;
			}

			type = other.type;
			updatedProperties = other.updatedProperties;
		}
	};

	typedef std::map<T, MergeTask> TaskMap;

	void addItem(const T& item) {
		std::lock_guard<std::mutex> l(mutex);
		queueTask(item, MergeTask(ADD_ITEM));
	}

	void removeItem(const T& item) {
		std::lock_guard<std::mutex> l(mutex);
		queueTask(item, MergeTask(REMOVE_ITEM));
	}

	void updateItem(const T& item, const PropertyIdSet& properties) {
		std::lock_guard<std::mutex> l(mutex);
		updatedProperties.insert(properties.begin(), properties.end());
		queueTask(item, MergeTask(UPDATE_ITEM, properties));
	}

	void clear() {
		std::lock_guard<std::mutex> l(mutex);
		updatedProperties.clear();
		tasks.clear();
	}

	/** Take the pending changes. */
	void get(TaskMap& tasks_, PropertyIdSet& updatedProperties_) {
		std::lock_guard<std::mutex> l(mutex);
		tasks_.swap(tasks);
		updatedProperties_.swap(updatedProperties);
	}

private:
	void queueTask(const T& item, MergeTask&& task) {
		auto i = tasks.find(item);
		if(i != tasks.end()) {
			i->second.merge(task);
			return;
		}

		tasks.emplace(item, std::move(task));
	}

	PropertyIdSet updatedProperties;
	std::mutex mutex;
	TaskMap tasks;
};

}
}

#endif
