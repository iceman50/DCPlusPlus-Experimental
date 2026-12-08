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
#include <dcpp/web/modules/ShareRootApi.h>

#include <dcpp/core/io/File.h>
#include <dcpp/hash/HashManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/Serializer.h>
#include <dcpp/web/modules/FavoriteDirectoryApi.h>
#include <dcpp/web/modules/FileTypeUtils.h>
#include <dcpp/web/modules/ShareProfileApi.h>
#include <dcpp/web/server/Timer.h>

#include <algorithm>
#include <ctime>

namespace dcpp {
namespace web {

namespace {

/** A path as the share keeps it: this system's separators and one at the end. */
std::string normalizeRoot(std::string path) {
	std::replace(path.begin(), path.end(), PATH_SEPARATOR == '\\' ? '/' : '\\', PATH_SEPARATOR);
	if(!path.empty() && path.back() != PATH_SEPARATOR) {
		path += PATH_SEPARATOR;
	}
	return path;
}

std::string lastFolder(const std::string& path) {
	auto trimmed = path;
	while(!trimmed.empty() && (trimmed.back() == PATH_SEPARATOR || trimmed.back() == '/')) {
		trimmed.pop_back();
	}
	const auto slash = trimmed.find_last_of("/\\");
	return slash == std::string::npos ? trimmed : trimmed.substr(slash + 1);
}

/** The profile ids a request lists: the default, or one made from the favorite hubs (those are not changed here). */
void checkProfiles(const json& body) {
	auto i = body.find("profiles");
	if(i == body.end() || i->is_null()) {
		return;
	}

	if(!i->is_array()) {
		JsonUtil::throwError("profiles", JsonException::ERROR_INVALID, "Field must be an array");
	}

	for(const auto& p: *i) {
		if(!p.is_number_integer() || !ShareProfileApi::isProfile(p.get<int>())) {
			JsonUtil::throwError("profiles", JsonException::ERROR_INVALID, "Share profile " + p.dump() + " was not found");
		}
	}
}

void saveSettings() {
	if(auto sm = SettingsManager::getInstance()) {
		sm->save();
	}
}

}

// ---- ShareRootItem -------------------------------------------------------------------------------

ShareRootItem::ShareRootItem(const std::string& path) : id(FavoriteDirectoryApi::makeId(path)), path(path) { }

ShareRootItem::Data ShareRootItem::getData() const {
	std::lock_guard<std::mutex> l(mutex);
	return data;
}

void ShareRootItem::setData(const Data& d) {
	std::lock_guard<std::mutex> l(mutex);
	data = d;
}

// ---- ShareRootUtils ------------------------------------------------------------------------------

const PropertyList ShareRootUtils::properties = {
	{ PROP_PATH, "path", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_VIRTUAL_NAME, "virtual_name", TYPE_TEXT, SERIALIZE_TEXT, SORT_CUSTOM },
	{ PROP_SIZE, "size", TYPE_SIZE, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_PROFILES, "profiles", TYPE_LIST_NUMERIC, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_INCOMING, "incoming", TYPE_NUMERIC_OTHER, SERIALIZE_BOOL, SORT_NUMERIC },
	{ PROP_LAST_REFRESH_TIME, "last_refresh_time", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_STATUS, "status", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_NUMERIC },
	{ PROP_TYPE, "type", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM }
};

const PropertyItemHandler<ShareRootItem::Ptr> ShareRootUtils::propertyHandler = {
	properties,
	ShareRootUtils::getStringInfo, ShareRootUtils::getNumericInfo, ShareRootUtils::compareItems,
	ShareRootUtils::serializeProperty, ShareRootUtils::filterItem
};

std::string ShareRootUtils::stateId(ShareRootItem::State state) {
	switch(state) {
	case ShareRootItem::STATE_NORMAL: return "normal";
	case ShareRootItem::STATE_PENDING: return "refresh_pending";
	case ShareRootItem::STATE_RUNNING: return "refresh_running";
	}
	return std::string();
}

namespace {
const char* stateText(ShareRootItem::State state) {
	switch(state) {
	case ShareRootItem::STATE_NORMAL: return "Normal";
	case ShareRootItem::STATE_PENDING: return "Refresh pending";
	case ShareRootItem::STATE_RUNNING: return "Refreshing";
	}
	return "";
}
}

json ShareRootUtils::serializeProperty(const ShareRootItem::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_PROFILES:
		return ShareProfileApi::serializeRootProfiles(item->getPath());
	case PROP_STATUS:
		return { { "id", stateId(d.state) }, { "str", stateText(d.state) }, { "refresh_task_id", json() } };
	case PROP_TYPE:
		return FileTypeUtils::serializeFolderType(d.files, d.directories);
	}
	return json();
}

std::string ShareRootUtils::getStringInfo(const ShareRootItem::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_PATH: return item->getPath();
	case PROP_VIRTUAL_NAME: return d.virtualName;
	case PROP_STATUS: return stateText(d.state);
	case PROP_TYPE: return FileTypeUtils::formatFolderContent(d.files, d.directories);
	}
	return std::string();
}

double ShareRootUtils::getNumericInfo(const ShareRootItem::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_SIZE: return static_cast<double>(d.size);
	case PROP_INCOMING: return 0;
	case PROP_LAST_REFRESH_TIME: return static_cast<double>(d.lastRefreshTime);
	case PROP_STATUS: return d.state;
	}
	return 0;
}

int ShareRootUtils::compareItems(const ShareRootItem::Ptr& a, const ShareRootItem::Ptr& b, int property) {
	const auto da = a->getData();
	const auto db = b->getData();
	switch(property) {
	case PROP_VIRTUAL_NAME:
		if(da.virtualName != db.virtualName) {
			return da.virtualName < db.virtualName ? -1 : 1;
		}
		return a->getPath() < b->getPath() ? -1 : (a->getPath() > b->getPath() ? 1 : 0);
	case PROP_TYPE: {
		const auto x = da.files + da.directories, y = db.files + db.directories;
		return x < y ? -1 : (x > y ? 1 : 0);
	}
	}
	return 0;
}

bool ShareRootUtils::filterItem(const ShareRootItem::Ptr& item, int property, const StringMatch&, double number) {
	return property == PROP_PROFILES && ShareProfileApi::isRootInProfile(item->getPath(), static_cast<int>(number));
}

// ---- ShareRootApi --------------------------------------------------------------------------------

ShareRootApi::ShareRootApi(Session* s) : SubscribableApiModule(s, Access::SHARE_VIEW), strand(*this),
	view("share_root_view", this, ShareRootUtils::propertyHandler, [this] { return getRoots(); })
{
	createSubscriptions({ "share_root_created", "share_root_updated", "share_root_removed" });

	handler(Access::SHARE_VIEW, METHOD_GET, {}, &ShareRootApi::handleGetRoots);
	handler(Access::SHARE_EDIT, METHOD_POST, {}, &ShareRootApi::handleAddRoot);
	handler(Access::SHARE_VIEW, METHOD_GET, { Param::base32("id_param") }, &ShareRootApi::handleGetRoot);
	handler(Access::SHARE_EDIT, METHOD_PATCH, { Param::base32("id_param") }, &ShareRootApi::handleUpdateRoot);
	handler(Access::SHARE_EDIT, METHOD_DELETE, { Param::base32("id_param") }, &ShareRootApi::handleRemoveRoot);

	if(auto sm = ShareManager::getInstance()) {
		for(const auto& d: sm->getDirectories()) {
			addRootItem(d.second);
		}

		sm->addListener(this);
	}

	if(auto hm = HashManager::getInstance()) {
		hm->addListener(this);
	}

	// Roots that are being hashed grow; show it now and then.
	timer = createTimer([this] { onTimer(); }, 5000);
	timer->start(false);
}

ShareRootApi::~ShareRootApi() {
	timer->stop(true);
	if(auto hm = HashManager::getInstance()) {
		hm->removeListener(this);
	}
	if(auto sm = ShareManager::getInstance()) {
		sm->removeListener(this);
	}
}

json ShareRootApi::serialize(const ShareRootItem::Ptr& item) {
	return Serializer::serializeItem(item, ShareRootUtils::propertyHandler);
}

std::vector<ShareRootItem::Ptr> ShareRootApi::getRoots() const {
	std::lock_guard<std::mutex> l(mutex);
	return roots;
}

ShareRootItem::Ptr ShareRootApi::findRoot(const std::string& path) const {
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& r: roots) {
		if(Util::stricmp(r->getPath(), path) == 0) {
			return r;
		}
	}
	return nullptr;
}

ShareRootItem::Ptr ShareRootApi::getRoot(ApiRequest& request) const {
	const auto& id = request.getStringParam("id_param");
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& r: roots) {
		if(r->getToken() == id) {
			return r;
		}
	}
	throw RequestException(status::not_found, "Root " + id + " not found");
}

ShareRootItem::Data ShareRootApi::readData(const ShareRootItem::Ptr& item, bool refreshed) const {
	auto data = item->getData();
	auto sm = ShareManager::getInstance();
	if(!sm) {
		return data;
	}

	const auto& path = item->getPath();
	for(const auto& d: sm->getDirectories()) {
		if(Util::stricmp(d.second, path) == 0) {
			data.virtualName = d.first;
			break;
		}
	}

	const auto size = sm->getShareSize(path);
	data.size = size < 0 ? 0 : size;
	if(auto info = sm->getItemByRealPath(path, true)) {
		data.files = info->files;
		data.directories = info->directories;
	}

	if(refreshed) {
		data.lastRefreshTime = static_cast<uint64_t>(time(nullptr));
	}

	if(sm->isDirectoryPending(path)) {
		data.state = sm->isRefreshing() ? ShareRootItem::STATE_RUNNING : ShareRootItem::STATE_PENDING;
	} else {
		data.state = fullRefresh ? ShareRootItem::STATE_RUNNING : ShareRootItem::STATE_NORMAL;
	}
	return data;
}

std::pair<ShareRootItem::Ptr, bool> ShareRootApi::addRootItem(const std::string& path) {
	if(auto existing = findRoot(path)) {
		return { existing, false };
	}

	auto item = std::make_shared<ShareRootItem>(path);
	item->setData(readData(item, false));

	std::lock_guard<std::mutex> l(mutex);
	for(const auto& r: roots) {
		if(Util::stricmp(r->getPath(), path) == 0) {
			return { r, false };
		}
	}
	roots.push_back(item);
	return { item, true };
}

void ShareRootApi::announceAdded(const ShareRootItem::Ptr& item) {
	strand.post([this, item] {
		view.onItemAdded(item);
		maybeSend("share_root_created", [&] { return serialize(item); });
	});
}

void ShareRootApi::refreshAll(bool refreshed, const std::string& onlyPath) {
	strand.post([this, refreshed, onlyPath] {
		for(const auto& item: getRoots()) {
			if(!onlyPath.empty() && Util::stricmp(item->getPath(), onlyPath) != 0) {
				continue;
			}

			const auto before = item->getData();
			auto after = readData(item, refreshed);
			if(!onlyPath.empty()) {
				// The scan that is announced has just ended, whatever the share still says.
				after.state = fullRefresh ? ShareRootItem::STATE_RUNNING : ShareRootItem::STATE_NORMAL;
			}

			PropertyIdSet changed;
			if(before.virtualName != after.virtualName) changed.insert(ShareRootUtils::PROP_VIRTUAL_NAME);
			if(before.size != after.size) changed.insert(ShareRootUtils::PROP_SIZE);
			if(before.files != after.files || before.directories != after.directories) changed.insert(ShareRootUtils::PROP_TYPE);
			if(before.lastRefreshTime != after.lastRefreshTime) changed.insert(ShareRootUtils::PROP_LAST_REFRESH_TIME);
			if(before.state != after.state) changed.insert(ShareRootUtils::PROP_STATUS);
			if(changed.empty()) {
				continue;
			}

			item->setData(after);
			maybeSend("share_root_updated", [&] { return serialize(item); });
			view.onItemUpdated(item, changed);
		}
	});
}

void ShareRootApi::onTimer() {
	if(hashed.exchange(false)) {
		refreshAll(false);
	}
}

int ShareRootApi::handleGetRoots(ApiRequest& request) {
	request.setResponseBody(Serializer::serializeItemList(ShareRootUtils::propertyHandler, getRoots()));
	return status::ok;
}

int ShareRootApi::handleGetRoot(ApiRequest& request) {
	request.setResponseBody(serialize(getRoot(request)));
	return status::ok;
}

int ShareRootApi::handleAddRoot(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto given = JsonUtil::getField<std::string>("path", body, false);
	if(!File::isAbsolute(given)) {
		JsonUtil::throwError("path", JsonException::ERROR_INVALID, "The path must be absolute");
	}

	const auto path = normalizeRoot(given);
	if(!File::isDirectory(path)) {
		JsonUtil::throwError("path", JsonException::ERROR_INVALID, "Directory " + path + " doesn't exist");
	}

	auto name = JsonUtil::getOptionalField<std::string>("virtual_name", body).value_or(std::string());
	if(name.empty()) {
		name = lastFolder(path);
	}

	checkProfiles(body);

	return answerFromCore(request, [this, keep = request.getSession(), path, name]() -> json {
		auto sm = ShareManager::getInstance();
		if(!sm) {
			throw RequestException(status::service_unavailable, "The share isn't available");
		}

		if(findRoot(path)) {
			JsonUtil::throwError("path", JsonException::ERROR_EXISTS, "Directory already shared");
		}

		try {
			sm->addDirectory(path, name);
		} catch(const ShareException& e) {
			JsonUtil::throwError("path", JsonException::ERROR_INVALID, e.getError());
		}

		saveSettings();

		auto added = addRootItem(path);
		if(added.second) {
			announceAdded(added.first);
		}
		return serialize(added.first);
	});
}

int ShareRootApi::handleUpdateRoot(ApiRequest& request) {
	auto item = getRoot(request);
	const auto& body = request.getRequestBody();
	checkProfiles(body);

	std::optional<std::string> name;
	if(body.is_object()) {
		auto i = body.find("virtual_name");
		if(i != body.end() && i->is_string()) {
			name = i->get<std::string>();
			if(name->empty()) {
				JsonUtil::throwError("virtual_name", JsonException::ERROR_INVALID, "Field can't be empty");
			}
		}
	}

	return answerFromCore(request, [this, keep = request.getSession(), item, name]() -> json {
		auto sm = ShareManager::getInstance();
		if(!sm) {
			throw RequestException(status::service_unavailable, "The share isn't available");
		}

		if(name && *name != item->getData().virtualName) {
			try {
				// The folder leaves the share and joins it again under the new name.
				sm->renameDirectory(item->getPath(), *name);
			} catch(const ShareException& e) {
				JsonUtil::throwError("virtual_name", JsonException::ERROR_INVALID, e.getError());
			}
			saveSettings();
		}

		auto current = findRoot(item->getPath());
		if(!current) {
			throw RequestException(status::not_found, "Root " + item->getToken() + " not found");
		}
		return serialize(current);
	});
}

int ShareRootApi::handleRemoveRoot(ApiRequest& request) {
	auto item = getRoot(request);
	return answerFromCore(request, [item]() -> json {
		if(auto sm = ShareManager::getInstance()) {
			sm->removeDirectory(item->getPath());
			saveSettings();
		}
		return json();
	});
}

void ShareRootApi::on(ShareManagerListener::RootAdded, const std::string& path) noexcept {
	auto added = addRootItem(path);
	if(added.second) {
		announceAdded(added.first);
	}
}

void ShareRootApi::on(ShareManagerListener::RootRemoved, const std::string& path) noexcept {
	ShareRootItem::Ptr removed;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = std::find_if(roots.begin(), roots.end(), [&](const ShareRootItem::Ptr& r) { return Util::stricmp(r->getPath(), path) == 0; });
		if(i == roots.end()) {
			return;
		}
		removed = *i;
		roots.erase(i);
	}

	strand.post([this, removed] {
		view.onItemRemoved(removed);
		maybeSend("share_root_removed", [&] { return serialize(removed); });
	});
}

void ShareRootApi::on(ShareManagerListener::RootScanned, const std::string& path) noexcept {
	refreshAll(true, path);
}

void ShareRootApi::on(ShareManagerListener::RefreshStarted, bool full) noexcept {
	if(full) {
		fullRefresh = true;
	}
	refreshAll(false);
}

void ShareRootApi::on(ShareManagerListener::RefreshCompleted) noexcept {
	const auto wasFull = fullRefresh.exchange(false);
	refreshAll(wasFull);
}

void ShareRootApi::on(HashManagerListener::TTHDone, const std::string&, const TTHValue&, int64_t, uint32_t, uint64_t) noexcept {
	hashed = true;
}

}
}
