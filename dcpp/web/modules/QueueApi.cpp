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
#include <dcpp/web/modules/QueueApi.h>

#include <dcpp/core/io/File.h>
#include <dcpp/hash/value/MerkleTree.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/queue/QueueManager.h>
#include <dcpp/search/SearchManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/transfer/download/Download.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/Serializer.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/FileTypeUtils.h>
#include <dcpp/web/modules/HubService.h>
#include <dcpp/web/modules/UserUtils.h>

#include <algorithm>
#include <map>

namespace dcpp {
namespace web {

namespace {

const char* priorityText(int id) {
	switch(id) {
	case 0:
	case 1: return "Paused";
	case 2: return "Lowest";
	case 3: return "Low";
	case 4: return "Normal";
	case 5: return "High";
	case 6: return "Highest";
	}
	return "Normal";
}

json serializePriority(int id) {
	return { { "id", id }, { "str", priorityText(id) }, { "auto", false } };
}

int percentOf(int64_t done, int64_t size) {
	return size > 0 ? static_cast<int>((std::min<int64_t>)(100, done * 100 / size)) : 0;
}

struct SourceCount {
	int online = 0;
	int total = 0;
};

SourceCount countSources(const std::vector<HintedUser>& sources) {
	SourceCount c;
	c.total = static_cast<int>(sources.size());
	for(const auto& s: sources) {
		if(s.user && s.user->isOnline()) {
			++c.online;
		}
	}
	return c;
}

SourceCount countSources(const std::vector<UserPtr>& sources) {
	SourceCount c;
	c.total = static_cast<int>(sources.size());
	for(const auto& u: sources) {
		if(u && u->isOnline()) {
			++c.online;
		}
	}
	return c;
}

std::string formatSources(const SourceCount& c) {
	return c.total == 0 ? "None" : std::to_string(c.online) + "/" + std::to_string(c.total) + " online";
}

json serializeSources(const SourceCount& c) {
	return { { "online", c.online }, { "total", c.total }, { "str", formatSources(c) } };
}

int compareSources(const SourceCount& a, const SourceCount& b) {
	if(a.online != b.online) {
		return a.online < b.online ? -1 : 1;
	}
	return a.total < b.total ? -1 : (a.total > b.total ? 1 : 0);
}

template<class T>
int compareValues(const T& a, const T& b) {
	return a < b ? -1 : (a > b ? 1 : 0);
}

std::string fileExtension(const std::string& target) {
	const auto name = Util::getFileName(target);
	const auto dot = name.rfind('.');
	return dot == std::string::npos ? std::string() : name.substr(dot);
}

std::string formatFileStatus(const QueueFile::Data& d) {
	if(d.finished) {
		return "Finished";
	}

	const auto pct = std::to_string(percentOf(d.downloaded, d.size)) + "%";
	if(d.priority <= 1) {
		return "Paused (" + pct + ")";
	}
	return (d.running ? "Running (" : "Waiting (") + pct + ")";
}

std::string formatBundleStatus(const QueueBundle::Data& d) {
	if(d.completed) {
		return "Finished";
	}

	const auto pct = std::to_string(percentOf(d.downloaded, d.size)) + "%";
	if(d.paused) {
		return "Paused (" + pct + ")";
	}
	return (d.speed > 0 ? "Running (" : "Waiting (") + pct + ")";
}

std::string displayName(const QueueFile::Data& d) {
	if(d.bundleRef) {
		const auto b = d.bundleRef->getData();
		if(!b->isFile && b->target.size() < d.target.size() && Util::strnicmp(d.target, b->target, b->target.size()) == 0) {
			return d.target.substr(b->target.size());
		}
	}
	return Util::getFileName(d.target);
}

/** The priority a request names: -1 (the default) when it names none. */
int readPriority(const json& body) {
	return JsonUtil::getOptionalRangeField<int>("priority", body, false, -1, 6).value_or(-1);
}

QueueItem::Priority corePriority(int api) {
	auto p = QueueService::fromApiPriority(api);
	return p == QueueItem::DEFAULT ? QueueItem::NORMAL : p;
}

std::string withSeparator(std::string folder) {
	if(!folder.empty() && folder.back() != PATH_SEPARATOR) {
		folder += PATH_SEPARATOR;
	}
	return folder;
}

std::string toLocalSeparators(std::string path) {
	std::replace(path.begin(), path.end(), PATH_SEPARATOR == '\\' ? '/' : '\\', PATH_SEPARATOR);
	return path;
}

/** The folder to download to: the request's, or the client's download folder. */
std::string readTargetDirectory(const json& body, const Session* session) {
	auto dir = JsonUtil::getOptionalFieldDefault<std::string>("target_directory", body, SETTING(DOWNLOAD_DIRECTORY));
	ParamMap params;
	params["username"] = session->getUser()->getUserName();
	dir = Util::formatParams(dir, params);
	dir = toLocalSeparators(dir);
	if(dir.empty()) {
		JsonUtil::throwError("target_directory", JsonException::ERROR_INVALID, "No download folder is set");
	}
	if(!File::isAbsolute(dir)) {
		JsonUtil::throwError("target_directory", JsonException::ERROR_INVALID, "The target directory must be an absolute path");
	}
	return withSeparator(dir);
}

std::string readTargetName(const json& body) {
	auto name = JsonUtil::getField<std::string>("target_name", body, false);
	name = Util::validateFileName(name);
	if(name.empty() || name == "." || name == "..") {
		JsonUtil::throwError("target_name", JsonException::ERROR_INVALID, "Invalid name");
	}
	return name;
}

TTHValue readTTH(const json& body, const std::string& field = "tth") {
	const auto tth = JsonUtil::getField<std::string>(field, body, false);
	if(!ApiModule::Param::base32(field).matches(tth)) {
		JsonUtil::throwError(field, JsonException::ERROR_INVALID, "Invalid TTH");
	}
	return TTHValue(tth);
}

QueueManager& queueManager() {
	auto qm = QueueManager::getInstance();
	if(!qm) {
		throw RequestException(status::service_unavailable, "The queue isn't available");
	}
	return *qm;
}

/** Send a search for each of the files' hash to the hubs that are connected; returns how many. */
int searchAlternates(WebServerManager& server, const std::vector<QueueFile::Ptr>& files) {
	StringList hubs;
	for(const auto& hub: server.getHubService().getHubs()) {
		if(hub->getSnapshot().state == HubEntry::STATE_CONNECTED) {
			hubs.push_back(hub->getUrl());
		}
	}

	auto sm = SearchManager::getInstance();
	if(!sm || hubs.empty()) {
		return 0;
	}

	int sent = 0;
	for(const auto& f: files) {
		const auto d = f->getData();
		if(d->finished || d->size <= 0) {
			continue;
		}

		auto who = hubs;
		if(sm->search(who, d->tth.toBase32(), 0, SearchManager::TYPE_TTH, SearchManager::SIZE_DONTCARE, "qa", StringList())) {
			++sent;
		}
	}
	return sent;
}

}

// ---- QueueFileUtils ------------------------------------------------------------------------------

const PropertyList QueueFileUtils::properties = {
	{ PROP_NAME, "name", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_TARGET, "target", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_TYPE, "type", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_SIZE, "size", TYPE_SIZE, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_STATUS, "status", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_BYTES_DOWNLOADED, "downloaded_bytes", TYPE_SIZE, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_PRIORITY, "priority", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_TIME_ADDED, "time_added", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_TIME_FINISHED, "time_finished", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_SPEED, "speed", TYPE_SPEED, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_SECONDS_LEFT, "seconds_left", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_SOURCES, "sources", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_BUNDLE, "bundle", TYPE_NUMERIC_OTHER, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_TTH, "tth", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT }
};

const PropertyItemHandler<QueueFile::Ptr> QueueFileUtils::propertyHandler = {
	properties,
	QueueFileUtils::getStringInfo, QueueFileUtils::getNumericInfo, QueueFileUtils::compareItems, QueueFileUtils::serializeProperty
};

std::string QueueFileUtils::getStringInfo(const QueueFile::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_NAME: return displayName(*d);
	case PROP_TARGET: return d->target;
	case PROP_TYPE: return FileTypeUtils::getExtension(d->target);
	case PROP_STATUS: return formatFileStatus(*d);
	case PROP_PRIORITY: return priorityText(d->priority);
	case PROP_SOURCES: return formatSources(countSources(*d->sources));
	case PROP_TTH: return d->tth.toBase32();
	}
	return std::string();
}

double QueueFileUtils::getNumericInfo(const QueueFile::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_SIZE: return static_cast<double>(d->size);
	case PROP_BYTES_DOWNLOADED: return static_cast<double>(d->downloaded);
	case PROP_PRIORITY: return d->priority;
	case PROP_TIME_ADDED: return static_cast<double>(d->added);
	case PROP_TIME_FINISHED: return static_cast<double>(d->timeFinished);
	case PROP_SPEED: return static_cast<double>(d->speed);
	case PROP_SECONDS_LEFT: return static_cast<double>(d->secondsLeft);
	case PROP_BUNDLE: return d->bundle ? static_cast<double>(d->bundle) : -1;
	}
	return 0;
}

int QueueFileUtils::compareItems(const QueueFile::Ptr& a, const QueueFile::Ptr& b, int property) {
	const auto da = a->getData();
	const auto db = b->getData();
	auto byFinished = [&]() -> int {
		if(da->finished != db->finished) {
			return da->finished ? 1 : -1;
		}
		return 0;
	};

	switch(property) {
	case PROP_NAME: return Util::stricmp(da->target, db->target);
	case PROP_TYPE: return Util::stricmp(fileExtension(da->target), fileExtension(db->target));
	case PROP_PRIORITY: {
		if(auto r = byFinished()) return r;
		return compareValues(da->priority, db->priority);
	}
	case PROP_STATUS: {
		if(auto r = byFinished()) return r;
		return compareValues(percentOf(da->downloaded, da->size), percentOf(db->downloaded, db->size));
	}
	case PROP_SOURCES: {
		if(auto r = byFinished()) return r;
		return compareSources(countSources(*da->sources), countSources(*db->sources));
	}
	}
	return 0;
}

json QueueFileUtils::serializeProperty(const QueueFile::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_NAME:
		return displayName(*d);
	case PROP_SOURCES:
		return serializeSources(countSources(*d->sources));
	case PROP_STATUS:
		return {
			{ "id", d->finished ? "completed" : "queued" },
			{ "downloaded", d->finished },
			{ "completed", d->finished },
			{ "failed", false },
			{ "str", formatFileStatus(*d) },
			{ "hook_error", json() }
		};
	case PROP_PRIORITY:
		return serializePriority(d->priority);
	case PROP_TYPE:
		return FileTypeUtils::serializeFileType(d->target);
	}
	return json();
}

PropertyIdSet QueueFileUtils::changedToProperties(int mask) {
	PropertyIdSet ids;
	if(mask & QueueFile::CHANGED_TARGET) { ids.insert(PROP_TARGET); ids.insert(PROP_NAME); ids.insert(PROP_TYPE); }
	if(mask & QueueFile::CHANGED_SIZE) { ids.insert(PROP_SIZE); ids.insert(PROP_STATUS); }
	if(mask & (QueueFile::CHANGED_STATUS | QueueFile::CHANGED_FINISHED)) {
		ids.insert(PROP_STATUS);
		ids.insert(PROP_TIME_FINISHED);
		ids.insert(PROP_BYTES_DOWNLOADED);
		ids.insert(PROP_SECONDS_LEFT);
		ids.insert(PROP_SPEED);
	}
	if(mask & QueueFile::CHANGED_PRIORITY) { ids.insert(PROP_PRIORITY); ids.insert(PROP_STATUS); }
	if(mask & QueueFile::CHANGED_BYTES) {
		ids.insert(PROP_STATUS);
		ids.insert(PROP_BYTES_DOWNLOADED);
		ids.insert(PROP_SECONDS_LEFT);
		ids.insert(PROP_SPEED);
	}
	if(mask & QueueFile::CHANGED_SOURCES) ids.insert(PROP_SOURCES);
	if(mask & QueueFile::CHANGED_BUNDLE) { ids.insert(PROP_BUNDLE); ids.insert(PROP_NAME); }
	return ids;
}

// ---- QueueBundleUtils ----------------------------------------------------------------------------

const PropertyList QueueBundleUtils::properties = {
	{ PROP_NAME, "name", TYPE_TEXT, SERIALIZE_TEXT, SORT_CUSTOM },
	{ PROP_TARGET, "target", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_TYPE, "type", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_SIZE, "size", TYPE_SIZE, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_STATUS, "status", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_BYTES_DOWNLOADED, "downloaded_bytes", TYPE_SIZE, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_PRIORITY, "priority", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_TIME_ADDED, "time_added", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_TIME_FINISHED, "time_finished", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_SPEED, "speed", TYPE_SPEED, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_SECONDS_LEFT, "seconds_left", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_SOURCES, "sources", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM }
};

const PropertyItemHandler<QueueBundle::Ptr> QueueBundleUtils::propertyHandler = {
	properties,
	QueueBundleUtils::getStringInfo, QueueBundleUtils::getNumericInfo, QueueBundleUtils::compareItems, QueueBundleUtils::serializeProperty
};

std::string QueueBundleUtils::getStringInfo(const QueueBundle::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_NAME: return d->name;
	case PROP_TARGET: return d->target;
	case PROP_TYPE: return d->isFile ? FileTypeUtils::getExtension(d->target) : FileTypeUtils::formatFolderContent(d->files, d->directories);
	case PROP_STATUS: return formatBundleStatus(*d);
	case PROP_PRIORITY: return priorityText(d->priority);
	case PROP_SOURCES: return formatSources(countSources(*d->sources));
	}
	return std::string();
}

double QueueBundleUtils::getNumericInfo(const QueueBundle::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_SIZE: return static_cast<double>(d->size);
	case PROP_PRIORITY: return d->priority;
	case PROP_TIME_ADDED: return static_cast<double>(d->added);
	case PROP_TIME_FINISHED: return static_cast<double>(d->timeFinished);
	case PROP_BYTES_DOWNLOADED: return static_cast<double>(d->downloaded);
	case PROP_SPEED: return static_cast<double>(d->speed);
	case PROP_SECONDS_LEFT: return static_cast<double>(d->secondsLeft);
	}
	return 0;
}

int QueueBundleUtils::compareItems(const QueueBundle::Ptr& a, const QueueBundle::Ptr& b, int property) {
	const auto da = a->getData();
	const auto db = b->getData();
	auto byCompleted = [&]() -> int {
		if(da->completed != db->completed) {
			return da->completed ? 1 : -1;
		}
		return 0;
	};

	switch(property) {
	case PROP_NAME: {
		if(da->isFile != db->isFile) {
			return da->isFile ? 1 : -1;
		}
		return Util::stricmp(da->name, db->name);
	}
	case PROP_TYPE: {
		if(da->isFile != db->isFile) {
			return da->isFile ? 1 : -1;
		}
		if(!da->isFile) {
			const auto x = da->files + da->directories, y = db->files + db->directories;
			return compareValues(x, y);
		}
		return Util::stricmp(fileExtension(da->target), fileExtension(db->target));
	}
	case PROP_PRIORITY: {
		if(auto r = byCompleted()) return r;
		return compareValues(da->priority, db->priority);
	}
	case PROP_STATUS: {
		if(auto r = byCompleted()) return r;
		return compareValues(percentOf(da->downloaded, da->size), percentOf(db->downloaded, db->size));
	}
	case PROP_SOURCES: {
		if(auto r = byCompleted()) return r;
		return compareSources(countSources(*da->sources), countSources(*db->sources));
	}
	}
	return 0;
}

json QueueBundleUtils::serializeProperty(const QueueBundle::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_SOURCES:
		return serializeSources(countSources(*d->sources));
	case PROP_STATUS:
		return {
			{ "id", d->completed ? "completed" : "queued" },
			{ "failed", false },
			{ "downloaded", d->completed },
			{ "completed", d->completed },
			{ "str", formatBundleStatus(*d) },
			{ "hook_error", json() }
		};
	case PROP_TYPE:
		return d->isFile ? FileTypeUtils::serializeFileType(d->target) : FileTypeUtils::serializeFolderType(d->files, d->directories);
	case PROP_PRIORITY:
		return serializePriority(d->priority);
	}
	return json();
}

PropertyIdSet QueueBundleUtils::changedToProperties(int mask) {
	PropertyIdSet ids;
	if(mask & QueueBundle::CHANGED_NAME) { ids.insert(PROP_NAME); ids.insert(PROP_TARGET); ids.insert(PROP_TYPE); }
	if(mask & QueueBundle::CHANGED_SIZE) { ids.insert(PROP_SIZE); ids.insert(PROP_TYPE); ids.insert(PROP_STATUS); }
	if(mask & QueueBundle::CHANGED_PRIORITY) { ids.insert(PROP_PRIORITY); ids.insert(PROP_STATUS); }
	if(mask & QueueBundle::CHANGED_STATUS) { ids.insert(PROP_STATUS); ids.insert(PROP_TIME_FINISHED); }
	if(mask & QueueBundle::CHANGED_SOURCES) ids.insert(PROP_SOURCES);
	if(mask & QueueBundle::CHANGED_TICK) {
		ids.insert(PROP_SECONDS_LEFT);
		ids.insert(PROP_SPEED);
		ids.insert(PROP_STATUS);
		ids.insert(PROP_BYTES_DOWNLOADED);
	}
	return ids;
}

// ---- QueueApi ------------------------------------------------------------------------------------

QueueApi::QueueApi(Session* s) : SubscribableApiModule(s, Access::QUEUE_VIEW), strand(*this),
	bundleView("queue_bundle_view", this, QueueBundleUtils::propertyHandler, [this] { return getService().getBundles(); }),
	fileView("queue_file_view", this, QueueFileUtils::propertyHandler, [this] { return getService().getFiles(); })
{
	createSubscriptions({
		"queue_bundle_added",
		"queue_bundle_removed",
		"queue_bundle_updated",

		// These are included in queue_bundle_updated events as well
		"queue_bundle_tick",
		"queue_bundle_content",
		"queue_bundle_priority",
		"queue_bundle_status",
		"queue_bundle_sources",

		"queue_file_added",
		"queue_file_removed",
		"queue_file_updated",

		// These are included in queue_file_updated events as well
		"queue_file_priority",
		"queue_file_status",
		"queue_file_sources",
		"queue_file_tick"
	});

	// Bundles
	handler(Access::QUEUE_VIEW, METHOD_GET, { Param::exact("bundles"), Param::number("start_pos"), Param::number("max_count") }, &QueueApi::handleGetBundles);
	handler(Access::QUEUE_EDIT, METHOD_POST, { Param::exact("bundles"), Param::exact("remove_completed") }, &QueueApi::handleRemoveCompletedBundles);
	handler(Access::QUEUE_EDIT, METHOD_POST, { Param::exact("bundles"), Param::exact("priority") }, &QueueApi::handleBundlePriorities);

	handler(Access::DOWNLOAD, METHOD_POST, { Param::exact("bundles"), Param::exact("file") }, &QueueApi::handleAddFileBundle);
	handler(Access::DOWNLOAD, METHOD_POST, { Param::exact("bundles"), Param::exact("directory") }, &QueueApi::handleAddDirectoryBundle);

	handler(Access::QUEUE_VIEW, METHOD_GET, { Param::exact("bundles"), Param::number("id_param"), Param::exact("files"), Param::number("start_pos"), Param::number("max_count") }, &QueueApi::handleGetBundleFiles);
	handler(Access::QUEUE_VIEW, METHOD_GET, { Param::exact("bundles"), Param::number("id_param"), Param::exact("sources") }, &QueueApi::handleGetBundleSources);
	handler(Access::QUEUE_EDIT, METHOD_DELETE, { Param::exact("bundles"), Param::number("id_param"), Param::exact("sources"), Param::base32("cid_param") }, &QueueApi::handleRemoveBundleSource);

	handler(Access::QUEUE_VIEW, METHOD_GET, { Param::exact("bundles"), Param::number("id_param") }, &QueueApi::handleGetBundle);
	handler(Access::QUEUE_EDIT, METHOD_POST, { Param::exact("bundles"), Param::number("id_param"), Param::exact("remove") }, &QueueApi::handleRemoveBundle);
	handler(Access::QUEUE_EDIT, METHOD_POST, { Param::exact("bundles"), Param::number("id_param"), Param::exact("priority") }, &QueueApi::handleBundlePriority);

	handler(Access::QUEUE_EDIT, METHOD_POST, { Param::exact("bundles"), Param::number("id_param"), Param::exact("search") }, &QueueApi::handleSearchBundleAlternates);
	handler(Access::QUEUE_EDIT, METHOD_POST, { Param::exact("bundles"), Param::number("id_param"), Param::exact("share") }, &QueueApi::handleShareBundle);

	// Files
	handler(Access::QUEUE_VIEW, METHOD_GET, { Param::exact("files"), Param::base32("tth_param") }, &QueueApi::handleGetFilesByTTH);

	handler(Access::QUEUE_VIEW, METHOD_GET, { Param::exact("files"), Param::number("id_param") }, &QueueApi::handleGetFile);
	handler(Access::QUEUE_EDIT, METHOD_POST, { Param::exact("files"), Param::number("id_param"), Param::exact("search") }, &QueueApi::handleSearchFileAlternates);
	handler(Access::QUEUE_EDIT, METHOD_POST, { Param::exact("files"), Param::number("id_param"), Param::exact("priority") }, &QueueApi::handleFilePriority);
	handler(Access::QUEUE_EDIT, METHOD_POST, { Param::exact("files"), Param::number("id_param"), Param::exact("remove") }, &QueueApi::handleRemoveFile);

	handler(Access::QUEUE_VIEW, METHOD_GET, { Param::exact("files"), Param::number("id_param"), Param::exact("sources") }, &QueueApi::handleGetFileSources);
	handler(Access::QUEUE_EDIT, METHOD_DELETE, { Param::exact("files"), Param::number("id_param"), Param::exact("sources"), Param::base32("cid_param") }, &QueueApi::handleRemoveFileSource);

	handler(Access::QUEUE_VIEW, METHOD_GET, { Param::exact("files"), Param::number("id_param"), Param::exact("segments") }, &QueueApi::handleGetFileSegments);

	handler(Access::QUEUE_EDIT, METHOD_DELETE, { Param::exact("sources"), Param::base32("cid_param") }, &QueueApi::handleRemoveSource);
	handler(Access::ANY, METHOD_POST, { Param::exact("find_dupe_paths") }, &QueueApi::handleFindDupePaths);
	handler(Access::ANY, METHOD_POST, { Param::exact("check_path_queued") }, &QueueApi::handleIsPathQueued);

	getService().addListener(this);
}

QueueApi::~QueueApi() {
	getService().removeListener(this);
}

QueueService& QueueApi::getService() const noexcept {
	return session->getServer()->getQueue();
}

QueueBundle::Ptr QueueApi::getBundle(ApiRequest& request) const {
	auto b = getService().findBundle(static_cast<uint32_t>(request.getTokenParam()));
	if(!b) {
		throw RequestException(status::not_found, "Bundle " + request.getStringParam("id_param") + " was not found");
	}
	return b;
}

QueueFile::Ptr QueueApi::getFile(ApiRequest& request) const {
	auto f = getService().findFile(static_cast<uint32_t>(request.getTokenParam()));
	if(!f) {
		throw RequestException(status::not_found, "File not found");
	}
	return f;
}

// ---- Bundles ---------------------------------------------------------------------------------------

int QueueApi::handleGetBundles(ApiRequest& request) {
	const auto start = request.getRangeParam("start_pos");
	const auto count = request.getRangeParam("max_count");
	request.setResponseBody(Serializer::serializeFromPosition(start, count, getService().getBundles(), [](const QueueBundle::Ptr& b) {
		return Serializer::serializeItem(b, QueueBundleUtils::propertyHandler);
	}));
	return status::ok;
}

int QueueApi::handleGetBundle(ApiRequest& request) {
	request.setResponseBody(Serializer::serializeItem(getBundle(request), QueueBundleUtils::propertyHandler));
	return status::ok;
}

int QueueApi::handleGetBundleFiles(ApiRequest& request) {
	auto bundle = getBundle(request);
	auto files = getService().getBundleFiles(bundle);
	std::sort(files.begin(), files.end(), [](const QueueFile::Ptr& a, const QueueFile::Ptr& b) {
		return Util::stricmp(a->getData()->target, b->getData()->target) < 0;
	});

	const auto start = request.getRangeParam("start_pos");
	const auto count = request.getRangeParam("max_count");
	request.setResponseBody(Serializer::serializeFromPosition(start, count, files, [](const QueueFile::Ptr& f) {
		return Serializer::serializeItem(f, QueueFileUtils::propertyHandler);
	}));
	return status::ok;
}

int QueueApi::handleGetBundleSources(ApiRequest& request) {
	auto bundle = getBundle(request);

	struct Entry {
		HintedUser user;
		int files = 0;
		int64_t size = 0;
	};
	std::map<std::string, Entry> sources;
	for(const auto& f: getService().getBundleFiles(bundle)) {
		const auto d = f->getData();
		if(d->finished) {
			continue;
		}
		for(const auto& s: *d->sources) {
			auto& e = sources[s.user->getCID().toBase32()];
			e.user = s;
			++e.files;
			e.size += d->size;
		}
	}

	auto ret = json::array();
	for(const auto& s: sources) {
		ret.push_back({
			{ "id", s.first },
			{ "user", UserUtils::serializeHintedUser(s.second.user.user, s.second.user.hint) },
			{ "last_speed", 0 },
			{ "files", s.second.files },
			{ "size", s.second.size }
		});
	}

	request.setResponseBody(ret);
	return status::ok;
}

int QueueApi::handleRemoveBundleSource(ApiRequest& request) {
	auto bundle = getBundle(request);
	const auto cid = request.getStringParam("cid_param");
	auto targets = std::make_shared<std::vector<std::string>>();
	UserPtr user;
	for(const auto& f: getService().getBundleFiles(bundle)) {
		const auto d = f->getData();
		if(d->finished) {
			continue;
		}
		for(const auto& s: *d->sources) {
			if(s.user->getCID().toBase32() == cid) {
				user = s.user;
				targets->push_back(d->target);
			}
		}
	}

	if(!user) {
		request.setResponseBody({ { "count", 0 } });
		return status::ok;
	}

	return answerFromCore(request, [keep = request.getSession(), user, targets]() -> json {
		auto& qm = queueManager();
		for(const auto& t: *targets) {
			qm.removeSource(t, user, QueueItem::Source::FLAG_REMOVED);
		}
		return { { "count", targets->size() } };
	});
}

int QueueApi::handleRemoveBundle(ApiRequest& request) {
	auto bundle = getBundle(request);
	const auto removeFinished = JsonUtil::getOptionalFieldDefault<bool>("remove_finished", request.getRequestBody(), false);
	auto files = getService().getBundleFiles(bundle);

	return answerFromCore(request, [this, keep = request.getSession(), files, removeFinished]() -> json {
		auto& qm = queueManager();
		for(const auto& f: files) {
			const auto d = f->getData();
			if(d->finished && removeFinished) {
				File::deleteFile(d->target);
			}

			if(d->retained) {
				getService().forgetRetained(f);
			} else {
				qm.remove(d->target);
			}
		}
		return json();
	});
}

int QueueApi::handleRemoveCompletedBundles(ApiRequest& request) {
	std::vector<QueueFile::Ptr> files;
	size_t count = 0;
	for(const auto& b: getService().getBundles()) {
		if(b->getData()->completed) {
			++count;
			for(const auto& f: getService().getBundleFiles(b)) {
				files.push_back(f);
			}
		}
	}

	return answerFromCore(request, [this, keep = request.getSession(), files, count]() -> json {
		auto& qm = queueManager();
		for(const auto& f: files) {
			if(f->getData()->retained) {
				getService().forgetRetained(f);
			} else {
				qm.remove(f->getData()->target);
			}
		}
		return { { "count", count } };
	});
}

int QueueApi::handleBundlePriorities(ApiRequest& request) {
	const auto priority = corePriority(readPriority(request.getRequestBody()));
	auto files = getService().getFiles();
	return answerFromCore(request, [keep = request.getSession(), files, priority]() -> json {
		auto& qm = queueManager();
		for(const auto& f: files) {
			const auto d = f->getData();
			if(!d->finished) {
				qm.setPriority(d->target, priority);
			}
		}
		return json();
	});
}

int QueueApi::handleBundlePriority(ApiRequest& request) {
	auto bundle = getBundle(request);
	const auto priority = corePriority(readPriority(request.getRequestBody()));
	auto files = getService().getBundleFiles(bundle);
	return answerFromCore(request, [keep = request.getSession(), files, priority]() -> json {
		auto& qm = queueManager();
		for(const auto& f: files) {
			const auto d = f->getData();
			if(!d->finished) {
				qm.setPriority(d->target, priority);
			}
		}
		return json();
	});
}

int QueueApi::handleSearchBundleAlternates(ApiRequest& request) {
	auto bundle = getBundle(request);
	auto files = getService().getBundleFiles(bundle);
	return answerFromCore(request, [keep = request.getSession(), files]() -> json {
		const auto sent = searchAlternates(*keep->getServer(), files);
		if(sent == 0) {
			throw RequestException(status::bad_request, "No files to search for");
		}
		return { { "sent", sent } };
	});
}

int QueueApi::handleShareBundle(ApiRequest& request) {
	getBundle(request);
	request.setResponseErrorStr("This action can only be performed for bundles that have failed content validation");
	return status::precondition_failed;
}

int QueueApi::handleAddFileBundle(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto dir = readTargetDirectory(body, request.getSession().get());
	const auto name = readTargetName(body);
	const auto priority = readPriority(body);
	const auto size = JsonUtil::getField<int64_t>("size", body, false);
	if(size < 0) {
		JsonUtil::throwError("size", JsonException::ERROR_INVALID, "Invalid size");
	}
	const auto tth = readTTH(body);

	UserUtils::UserInput source;
	if(body.contains("user") && !body["user"].is_null()) {
		source = UserUtils::readUser(body);
	}

	const auto target = dir + name;
	return answerFromCore(request, [this, keep = request.getSession(), target, size, tth, source, priority]() -> json {
		auto& qm = queueManager();
		const bool existed = getService().findFile(target) != nullptr;
		try {
			if(source.user) {
				qm.add(target, size, tth, HintedUser(source.user, source.hubUrl), 0);
			} else {
				qm.addMagnet(target, size, tth);
			}
		} catch(const Exception& e) {
			throw RequestException(status::bad_request, e.getError());
		}

		if(priority >= 0) {
			qm.setPriority(target, corePriority(priority));
		}

		auto file = getService().findFile(target);
		if(!file) {
			throw RequestException(status::bad_request, "The file was not added to the queue (zero-byte files are created and not queued)");
		}

		auto bundle = getService().getBundleOf(file);
		if(!bundle) {
			throw RequestException(status::internal_server_error, "The file has no bundle");
		}
		return { { "id", bundle->getToken() }, { "merged", existed } };
	});
}

int QueueApi::handleAddDirectoryBundle(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto dir = readTargetDirectory(body, request.getSession().get());
	const auto name = readTargetName(body);
	const auto priority = readPriority(body);

	UserUtils::UserInput source;
	if(body.contains("user") && !body["user"].is_null()) {
		source = UserUtils::readUser(body);
	}

	struct FileInfo {
		std::string target;
		int64_t size;
		TTHValue tth;
		int priority;
	};
	std::vector<FileInfo> files;
	const auto root = withSeparator(dir + name);
	const auto& list = JsonUtil::rawField("files", body, true);
	if(!list.is_array()) {
		JsonUtil::throwError("files", JsonException::ERROR_INVALID, "Field must be an array");
	}

	for(const auto& f: list) {
		const auto fileName = toLocalSeparators(JsonUtil::getField<std::string>("name", f, false));
		if(fileName.empty() || fileName.find("..") != std::string::npos || fileName.front() == PATH_SEPARATOR) {
			JsonUtil::throwError("files", JsonException::ERROR_INVALID, "Invalid file name: " + fileName);
		}

		const auto size = JsonUtil::getField<int64_t>("size", f, false);
		if(size < 0) {
			JsonUtil::throwError("files", JsonException::ERROR_INVALID, "Invalid size for " + fileName);
		}

		files.push_back({ root + fileName, size, readTTH(f), readPriority(f) });
	}

	return answerFromCore(request, [this, keep = request.getSession(), root, files, source, priority]() -> json {
		auto& qm = queueManager();
		getService().addBundleRoot(root);

		int queued = 0, failed = 0;
		std::string error;
		QueueFile::Ptr first;
		for(const auto& f: files) {
			try {
				if(source.user) {
					qm.add(f.target, f.size, f.tth, HintedUser(source.user, source.hubUrl), 0);
				} else {
					qm.addMagnet(f.target, f.size, f.tth);
				}
			} catch(const Exception& e) {
				error = e.getError();
				++failed;
				continue;
			}

			const auto prio = f.priority >= 0 ? f.priority : priority;
			if(prio >= 0) {
				qm.setPriority(f.target, corePriority(prio));
			}

			auto file = getService().findFile(f.target);
			if(file) {
				++queued;
				if(!first) {
					first = file;
				}
			} else {
				++failed;
			}
		}

		QueueBundle::Ptr bundle = first ? getService().getBundleOf(first) : nullptr;
		if(!bundle) {
			throw RequestException(status::bad_request, error.empty() ? "No files were queued" : error);
		}

		return {
			{ "files_queued", queued },
			{ "files_updated", 0 },
			{ "files_failed", failed },
			{ "error", error },
			{ "bundle", { { "id", bundle->getToken() }, { "merged", false } } }
		};
	});
}

// ---- Files -----------------------------------------------------------------------------------------

int QueueApi::handleGetFilesByTTH(ApiRequest& request) {
	auto files = getService().findFiles(TTHValue(request.getStringParam("tth_param")));
	request.setResponseBody(Serializer::serializeItemList(QueueFileUtils::propertyHandler, files));
	return status::ok;
}

int QueueApi::handleGetFile(ApiRequest& request) {
	request.setResponseBody(Serializer::serializeItem(getFile(request), QueueFileUtils::propertyHandler));
	return status::ok;
}

int QueueApi::handleSearchFileAlternates(ApiRequest& request) {
	auto file = getFile(request);
	return answerFromCore(request, [keep = request.getSession(), file]() -> json {
		searchAlternates(*keep->getServer(), { file });
		return json();
	});
}

int QueueApi::handleFilePriority(ApiRequest& request) {
	auto file = getFile(request);
	if(!getService().getBundleOf(file)) {
		throw RequestException(status::bad_request, "This method may only be used for bundle files");
	}

	const auto priority = corePriority(readPriority(request.getRequestBody()));
	return answerFromCore(request, [keep = request.getSession(), file, priority]() -> json {
		queueManager().setPriority(file->getData()->target, priority);
		return json();
	});
}

int QueueApi::handleRemoveFile(ApiRequest& request) {
	auto file = getFile(request);
	const auto removeFinished = JsonUtil::getOptionalFieldDefault<bool>("remove_finished", request.getRequestBody(), false);
	return answerFromCore(request, [this, keep = request.getSession(), file, removeFinished]() -> json {
		const auto d = file->getData();
		if(d->finished && removeFinished) {
			File::deleteFile(d->target);
		}

		if(d->retained) {
			getService().forgetRetained(file);
		} else {
			queueManager().remove(d->target);
		}
		return json();
	});
}

int QueueApi::handleGetFileSources(ApiRequest& request) {
	auto file = getFile(request);
	auto ret = json::array();
	for(const auto& s: *file->getData()->sources) {
		ret.push_back({
			{ "id", s.user->getCID().toBase32() },
			{ "user", UserUtils::serializeHintedUser(s.user, s.hint) },
			{ "last_speed", 0 }
		});
	}

	request.setResponseBody(ret);
	return status::ok;
}

int QueueApi::handleRemoveFileSource(ApiRequest& request) {
	auto file = getFile(request);
	const auto cid = request.getStringParam("cid_param");
	UserPtr user;
	for(const auto& s: *file->getData()->sources) {
		if(s.user->getCID().toBase32() == cid) {
			user = s.user;
		}
	}

	if(!user) {
		throw RequestException(status::not_found, "User " + cid + " was not found");
	}

	return answerFromCore(request, [keep = request.getSession(), file, user]() -> json {
		queueManager().removeSource(file->getData()->target, user, QueueItem::Source::FLAG_REMOVED);
		return json();
	});
}

int QueueApi::handleGetFileSegments(ApiRequest& request) {
	auto file = getFile(request);
	return answerFromCore(request, [keep = request.getSession(), file]() -> json {
		const auto d = file->getData();
		auto serialize = [](const Segment& s) { return json({ { "start", s.getStart() }, { "size", s.getSize() } }); };

		json running = json::array(), progress = json::array(), done = json::array();
		if(d->finished) {
			done.push_back(serialize(Segment(0, d->size)));
		} else {
			auto target = d->target;
			queueManager().lockedOperation([&](const QueueItem::StringMap& queue) {
				auto i = queue.find(&target);
				if(i == queue.end()) {
					return;
				}

				for(const auto& s: i->second->getDone()) {
					done.push_back(serialize(s));
				}
				for(auto download: i->second->getDownloads()) {
					running.push_back(serialize(download->getSegment()));
					progress.push_back(serialize(Segment(download->getStartPos(), download->getPos())));
				}
			});
		}

		return {
			{ "block_size", TigerTree::calcBlockSize(d->size, 10) },
			{ "running", running },
			{ "running_progress", progress },
			{ "done", done }
		};
	});
}

// ---- Anything --------------------------------------------------------------------------------------

int QueueApi::handleRemoveSource(ApiRequest& request) {
	const auto cid = request.getStringParam("cid_param");
	auto user = ClientManager::getInstance()->findUser(CID(cid));
	if(!user) {
		throw RequestException(status::not_found, "User " + cid + " was not found");
	}

	size_t count = 0;
	for(const auto& f: getService().getFiles()) {
		const auto d = f->getData();
		if(d->finished) {
			continue;
		}
		for(const auto& s: *d->sources) {
			if(s.user == user) {
				++count;
				break;
			}
		}
	}

	return answerFromCore(request, [keep = request.getSession(), user, count]() -> json {
		queueManager().removeSource(user, QueueItem::Source::FLAG_REMOVED);
		return { { "count", count } };
	});
}

int QueueApi::handleFindDupePaths(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	auto ret = json::array();

	auto path = JsonUtil::getOptionalField<std::string>("path", body);
	if(path) {
		// Partial paths are fine: only the last name counts.
		auto trimmed = *path;
		while(!trimmed.empty() && (trimmed.back() == '/' || trimmed.back() == '\\')) {
			trimmed.pop_back();
		}
		const auto slash = trimmed.find_last_of("/\\");
		const auto name = slash == std::string::npos ? trimmed : trimmed.substr(slash + 1);
		if(!name.empty()) {
			for(const auto& b: getService().getBundles()) {
				const auto d = b->getData();
				if(!d->isFile && Util::stricmp(d->name, name) == 0) {
					ret.push_back(d->target);
				}
			}
		}
	} else {
		const auto tth = readTTH(body);
		for(const auto& f: getService().findFiles(tth)) {
			ret.push_back(f->getData()->target);
		}
	}

	request.setResponseBody(ret);
	return status::ok;
}

int QueueApi::handleIsPathQueued(ApiRequest& request) {
	const auto path = toLocalSeparators(JsonUtil::getField<std::string>("path", request.getRequestBody(), false));
	QueueBundle::Ptr bundle;
	if(auto file = getService().findFile(path)) {
		bundle = getService().getBundleOf(file);
	}

	if(!bundle) {
		const auto folder = Text::toLower(withSeparator(path));
		for(const auto& b: getService().getBundles()) {
			const auto d = b->getData();
			const auto target = Text::toLower(d->target);
			if(!d->isFile && (folder.compare(0, target.size(), target) == 0 || target.compare(0, folder.size(), folder) == 0)) {
				bundle = b;
				break;
			}
		}
	}

	request.setResponseBody({
		{ "bundle", !bundle ? json() : json({ { "id", bundle->getToken() }, { "completed", bundle->getData()->completed } }) }
	});
	return status::ok;
}

// ---- Events ----------------------------------------------------------------------------------------

void QueueApi::sendFileUpdate(const QueueFile::Ptr& file, int mask) {
	const auto ids = QueueFileUtils::changedToProperties(mask);
	fileView.onItemUpdated(file, ids);

	auto full = [&] { return Serializer::serializeItem(file, QueueFileUtils::propertyHandler); };
	if(mask & QueueFile::CHANGED_SOURCES) maybeSend("queue_file_sources", full);
	if(mask & (QueueFile::CHANGED_STATUS | QueueFile::CHANGED_FINISHED)) maybeSend("queue_file_status", full);
	if(mask & QueueFile::CHANGED_PRIORITY) maybeSend("queue_file_priority", full);
	if(mask & QueueFile::CHANGED_BYTES) maybeSend("queue_file_tick", full);

	maybeSend("queue_file_updated", [&] {
		// Always with the bundle, so clients can tell where the file is.
		auto withBundle = ids;
		withBundle.insert(QueueFileUtils::PROP_BUNDLE);
		return Serializer::serializePartialItem(file, QueueFileUtils::propertyHandler, withBundle);
	});
}

void QueueApi::sendBundleUpdate(const QueueBundle::Ptr& bundle, int mask) {
	const auto ids = QueueBundleUtils::changedToProperties(mask);
	bundleView.onItemUpdated(bundle, ids);

	auto full = [&] { return Serializer::serializeItem(bundle, QueueBundleUtils::propertyHandler); };
	if(mask & (QueueBundle::CHANGED_NAME | QueueBundle::CHANGED_SIZE)) maybeSend("queue_bundle_content", full);
	if(mask & QueueBundle::CHANGED_PRIORITY) maybeSend("queue_bundle_priority", full);
	if(mask & QueueBundle::CHANGED_STATUS) maybeSend("queue_bundle_status", full);
	if(mask & QueueBundle::CHANGED_SOURCES) maybeSend("queue_bundle_sources", full);
	if(mask & QueueBundle::CHANGED_TICK) maybeSend("queue_bundle_tick", full);

	maybeSend("queue_bundle_updated", [&] { return Serializer::serializePartialItem(bundle, QueueBundleUtils::propertyHandler, ids); });
}

void QueueApi::on(QueueServiceListener::FileAdded, const QueueFile::Ptr& file) noexcept {
	strand.post([this, file] {
		fileView.onItemAdded(file);
		maybeSend("queue_file_added", [&] { return Serializer::serializeItem(file, QueueFileUtils::propertyHandler); });
	});
}

void QueueApi::on(QueueServiceListener::FileRemoved, const QueueFile::Ptr& file) noexcept {
	strand.post([this, file] {
		fileView.onItemRemoved(file);
		maybeSend("queue_file_removed", [&] { return Serializer::serializeItem(file, QueueFileUtils::propertyHandler); });
	});
}

void QueueApi::on(QueueServiceListener::FileUpdated, const QueueFile::Ptr& file, int mask) noexcept {
	strand.post([this, file, mask] { sendFileUpdate(file, mask); });
}

void QueueApi::on(QueueServiceListener::BundleAdded, const QueueBundle::Ptr& bundle) noexcept {
	strand.post([this, bundle] {
		bundleView.onItemAdded(bundle);
		maybeSend("queue_bundle_added", [&] { return Serializer::serializeItem(bundle, QueueBundleUtils::propertyHandler); });
	});
}

void QueueApi::on(QueueServiceListener::BundleRemoved, const QueueBundle::Ptr& bundle) noexcept {
	strand.post([this, bundle] {
		bundleView.onItemRemoved(bundle);
		maybeSend("queue_bundle_removed", [&] { return Serializer::serializeItem(bundle, QueueBundleUtils::propertyHandler); });
	});
}

void QueueApi::on(QueueServiceListener::BundleUpdated, const QueueBundle::Ptr& bundle, int mask) noexcept {
	strand.post([this, bundle, mask] { sendBundleUpdate(bundle, mask); });
}

}
}
