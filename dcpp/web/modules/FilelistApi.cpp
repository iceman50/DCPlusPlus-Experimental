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
#include <dcpp/web/modules/FilelistApi.h>

#include <dcpp/hub/ClientManager.h>
#include <dcpp/user/OnlineUser.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/WebServerSettings.h>
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/Serializer.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/DownloadUtils.h>
#include <dcpp/web/modules/FileTypeUtils.h>
#include <dcpp/web/modules/SearchApi.h>
#include <dcpp/web/modules/ShareProfileApi.h>
#include <dcpp/web/modules/UserUtils.h>

#include <chrono>

namespace dcpp {
namespace web {

using namespace DownloadUtils;

namespace {

const char* const HOOK_LOAD_DIRECTORY = "filelist_load_directory_hook";
const char* const HOOK_LOAD_FILE = "filelist_load_file_hook";

/** How long the hooks are asked about the items of one folder, in all. */
const std::chrono::seconds FILTER_BUDGET(30);
/** How many answers of the hooks are kept for a list. */
const size_t FILTER_KEEP = 100000;

/** A folder of a file list: "/" separated, starting and ending with "/". */
std::string readAdcDirectory(const json& body, const std::string& field, bool required) {
	std::string path = required ? JsonUtil::getField<std::string>(field, body, false) : JsonUtil::getOptionalFieldDefault<std::string>(field, body, "/");
	if(path.empty() || path.front() != '/' || path.back() != '/') {
		JsonUtil::throwError(field, JsonException::ERROR_INVALID, "The path must start and end with /");
	}
	return path;
}

std::string lastDirectory(const std::string& adcPath) {
	if(adcPath.size() < 2) {
		return std::string();
	}
	const auto end = adcPath.size() - 1;
	const auto start = adcPath.rfind('/', end - 1);
	return adcPath.substr(start + 1, end - start - 1);
}

/** What a partial list says about the share it is part of: what the user's hub says about them. */
void partialTotals(const FilelistEntry::Ptr& entry, int64_t& size, int64_t& files) {
	size = 0;
	files = 0;
	const auto user = entry->getUser();
	if(!user.user) {
		return;
	}

	for(const auto& id: ClientManager::getInstance()->getIdentities(user.user)) {
		size = std::max(size, id.getBytesShared());
		files = std::max(files, Util::toInt64(id.get("SF")));
	}
}

const char* downloadStateId(FilelistDirectoryDownload::State state) {
	switch(state) {
	case FilelistDirectoryDownload::STATE_PENDING: return "pending";
	case FilelistDirectoryDownload::STATE_QUEUED: return "queued";
	case FilelistDirectoryDownload::STATE_FAILED: return "failed";
	}
	return "pending";
}

json emptyBundleResult(const std::string& error) {
	return {
		{ "files_queued", 0 },
		{ "files_updated", 0 },
		{ "files_failed", 0 },
		{ "error", error },
		{ "bundle", nullptr }
	};
}

}

// ---- FilelistUtils ---------------------------------------------------------------------------------

const PropertyList FilelistUtils::properties = {
	{ PROP_NAME, "name", TYPE_TEXT, SERIALIZE_TEXT, SORT_CUSTOM },
	{ PROP_TYPE, "type", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_SIZE, "size", TYPE_SIZE, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_DATE, "time", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_PATH, "path", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_TTH, "tth", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_DUPE, "dupe", TYPE_NUMERIC_OTHER, SERIALIZE_CUSTOM, SORT_NUMERIC },
	{ PROP_COMPLETE, "complete", TYPE_NUMERIC_OTHER, SERIALIZE_BOOL, SORT_NUMERIC }
};

const PropertyItemHandler<FilelistItem::Ptr> FilelistUtils::propertyHandler = {
	properties,
	FilelistUtils::getStringInfo, FilelistUtils::getNumericInfo, FilelistUtils::compareItems, FilelistUtils::serializeProperty
};

json FilelistUtils::serializeProperty(const FilelistItem::Ptr& item, int property) {
	switch(property) {
	case PROP_TYPE:
		return item->directory ? FileTypeUtils::serializeFolderType(item->files, item->directories) : FileTypeUtils::serializeFileType(item->adcPath);
	case PROP_DUPE:
		return item->directory ? json() : SearchUtils::serializeFileDupe(item->dupe, item->tth);
	}
	return json();
}

std::string FilelistUtils::getStringInfo(const FilelistItem::Ptr& item, int property) {
	switch(property) {
	case PROP_NAME: return item->name;
	case PROP_PATH: return item->adcPath;
	case PROP_TYPE: return item->directory ? FileTypeUtils::formatFolderContent(item->files, item->directories) : FileTypeUtils::getExtension(item->adcPath);
	case PROP_TTH: return item->directory ? std::string() : item->tth.toBase32();
	}
	return std::string();
}

double FilelistUtils::getNumericInfo(const FilelistItem::Ptr& item, int property) {
	switch(property) {
	case PROP_SIZE: return static_cast<double>(item->size);
	case PROP_DATE: return static_cast<double>(item->date);
	case PROP_DUPE: return item->dupe;
	case PROP_COMPLETE: return item->complete ? 1 : 0;
	}
	return 0;
}

int FilelistUtils::compareItems(const FilelistItem::Ptr& a, const FilelistItem::Ptr& b, int property) {
	switch(property) {
	case PROP_NAME:
		if(a->directory != b->directory) {
			return a->directory ? -1 : 1;
		}
		return Util::stricmp(a->name, b->name);
	case PROP_TYPE:
		// Folders go first, by what is in them; files by their extension
		if(a->directory != b->directory) {
			return a->directory ? -1 : 1;
		}
		if(a->directory) {
			const auto left = a->files + a->directories;
			const auto right = b->files + b->directories;
			return left < right ? -1 : (left > right ? 1 : 0);
		}
		return Util::stricmp(FileTypeUtils::getExtension(a->name), FileTypeUtils::getExtension(b->name));
	}
	return 0;
}

// ---- FilelistSessionApi ----------------------------------------------------------------------------

FilelistSessionApi::FilelistSessionApi(FilelistApi* parent, const FilelistEntry::Ptr& entry) :
	EntityModule(parent, entry->getId()), parent(parent), entry(entry),
	directoryView("filelist_view", this, FilelistUtils::propertyHandler, [this] { return getVisibleItems(); })
{
	createSubscriptions({ "filelist_updated" });

	handler(Access::FILELISTS_VIEW, METHOD_PATCH, {}, &FilelistSessionApi::handleUpdateList);
	handler(Access::FILELISTS_VIEW, METHOD_POST, { Param::exact("directory") }, &FilelistSessionApi::handleChangeDirectory);
	handler(Access::FILELISTS_VIEW, METHOD_POST, { Param::exact("read") }, &FilelistSessionApi::handleSetRead);
	handler(Access::FILELISTS_VIEW, METHOD_GET, { Param::exact("items"), Param::number("start_pos"), Param::number("max_count") }, &FilelistSessionApi::handleGetItems);
	handler(Access::FILELISTS_VIEW, METHOD_GET, { Param::exact("items"), Param::number("id_param") }, &FilelistSessionApi::handleGetItem);
}

FilelistSessionApi::~FilelistSessionApi() {
}

FilelistService& FilelistSessionApi::getService() const noexcept {
	return parent->getService();
}

std::vector<FilelistItem::Ptr> FilelistSessionApi::getVisibleItems() {
	auto items = entry->getItems();

	auto& server = *session->getServer();
	auto& hooks = server.getHooks();
	const bool directoryHook = hooks.hasSubscribers(HOOK_LOAD_DIRECTORY);
	const bool fileHook = hooks.hasSubscribers(HOOK_LOAD_FILE);
	if(!directoryHook && !fileHook) {
		// What a hook that has left said doesn't count for the next one.
		std::unique_lock<std::mutex> l(entry->filterMutex, std::try_to_lock);
		if(l.owns_lock()) {
			entry->filtered.clear();
		}
		return items;
	}

	const int directoryTimeout = static_cast<int>(server.getSettings().get(WebServerSettings::FILELIST_LOAD_DIRECTORY_HOOK_TIMEOUT).num());
	const int fileTimeout = static_cast<int>(server.getSettings().get(WebServerSettings::FILELIST_LOAD_FILE_HOOK_TIMEOUT).num());
	const auto until = std::chrono::steady_clock::now() + FILTER_BUDGET;

	std::lock_guard<std::mutex> l(entry->filterMutex);
	auto& filtered = entry->filtered;
	std::vector<FilelistItem::Ptr> shown;
	shown.reserve(items.size());
	for(const auto& i: items) {
		if(!(i->directory ? directoryHook : fileHook)) {
			shown.push_back(i);
			continue;
		}

		bool allowed = true;
		const auto known = filtered.find(i->adcPath);
		if(known != filtered.end()) {
			allowed = known->second;
		} else if(std::chrono::steady_clock::now() < until) {
			const auto outcome = hooks.fire(i->directory ? HOOK_LOAD_DIRECTORY : HOOK_LOAD_FILE, i->directory ? directoryTimeout : fileTimeout, {
				{ i->directory ? "directory" : "file", Serializer::serializeItem(i, FilelistUtils::propertyHandler) },
				{ "filelist_id", entry->getId() }
			});
			allowed = !outcome.rejected;
			if(filtered.size() >= FILTER_KEEP) {
				filtered.clear();
			}
			filtered[i->adcPath] = allowed;
		}

		if(allowed) {
			shown.push_back(i);
		}
	}
	return shown;
}

int FilelistSessionApi::handleUpdateList(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	if(!entry->isOwn() && body.contains("hub_url") && body["hub_url"].is_string()) {
		getService().changeHub(entry, body["hub_url"].get<std::string>());
	}
	return status::no_content;
}

int FilelistSessionApi::handleChangeDirectory(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto path = readAdcDirectory(body, "list_path", true);
	const auto reload = JsonUtil::getOptionalFieldDefault<bool>("reload", body, false);

	if(entry->isPartial()) {
		// The folder may have to be asked from the user: that is done where the queue is used.
		// Not "this": the list, and this part of the module with it, may be closed before the work runs.
		return answerFromCore(request, [keep = request.getSession(), service = &getService(), list = entry, path, reload]() -> json {
			try {
				if(!service->changeDirectory(list, path, reload)) {
					throw RequestException(status::not_found, "The file list has no directory " + path);
				}
			} catch(const Exception& e) {
				throw RequestException(status::bad_request, e.getError());
			}
			return nullptr;
		});
	}

	if(!getService().changeDirectory(entry, path, reload)) {
		throw RequestException(status::not_found, "The file list has no directory " + path);
	}
	return status::no_content;
}

int FilelistSessionApi::handleSetRead(ApiRequest&) {
	getService().setRead(entry);
	return status::no_content;
}

int FilelistSessionApi::handleGetItems(ApiRequest& request) {
	const auto start = request.getRangeParam("start_pos");
	const auto count = request.getRangeParam("max_count");

	// A partial list that asks for another folder still shows the one it has.
	const auto location = entry->getLocation();
	if(!location || (!entry->isLoaded() && !entry->isPartial())) {
		throw RequestException(status::service_unavailable, "Filelist has not finished loading yet");
	}

	request.setResponseBody({
		{ "list_path", location->path },
		{ "items", Serializer::serializeFromPosition(start, count, getVisibleItems(), [](const FilelistItem::Ptr& i) {
			return Serializer::serializeItem(i, FilelistUtils::propertyHandler);
		}) }
	});
	return status::ok;
}

int FilelistSessionApi::handleGetItem(ApiRequest& request) {
	if(!entry->hasLocation()) {
		throw RequestException(status::service_unavailable, "Filelist has not finished loading yet");
	}

	const auto token = request.getStringParam("id_param");
	const auto item = entry->findItem(static_cast<uint32_t>(std::stoull(token)));
	if(!item) {
		throw RequestException(status::not_found, "Item " + token + " was not found");
	}

	request.setResponseBody(Serializer::serializeItem(item, FilelistUtils::propertyHandler));
	return status::ok;
}

void FilelistSessionApi::onUpdated(const std::set<std::string>& fields) {
	json data = json::object();
	for(const auto& f: fields) {
		if(f == "state") {
			data["state"] = FilelistApi::serializeState(entry);
		} else if(f == "location") {
			data["location"] = FilelistApi::serializeLocation(entry);
		} else if(f == "read") {
			data["read"] = entry->isRead();
		} else if(f == "user") {
			const auto user = entry->getUser();
			data["user"] = UserUtils::serializeHintedUser(user.user, user.hint);
		}
	}

	if(!data.empty()) {
		maybeSend("filelist_updated", [&] { return data; });
	}
}

void FilelistSessionApi::onLocationChanged() {
	directoryView.resetItems();
}

// ---- FilelistApi -----------------------------------------------------------------------------------

FilelistApi::FilelistApi(Session* s) : HookApiModule(s, Access::FILELISTS_VIEW, Access::FILELISTS_VIEW), strand(*this) {
	createSubscriptions({
		"filelist_created",
		"filelist_removed",
		"filelist_updated",
		"filelist_directory_download_added",
		"filelist_directory_download_removed",
		"filelist_directory_download_processed",
		"filelist_directory_download_failed"
	});

	createHook(HOOK_LOAD_DIRECTORY);
	createHook(HOOK_LOAD_FILE);

	handler(Access::FILELISTS_VIEW, METHOD_GET, {}, &FilelistApi::handleGetLists);
	handler(Access::FILELISTS_EDIT, METHOD_POST, {}, &FilelistApi::handlePostList);
	handler(Access::FILELISTS_EDIT, METHOD_POST, { Param::exact("self") }, &FilelistApi::handleOwnList);

	handler(Access::DOWNLOAD, METHOD_GET, { Param::exact("directory_downloads") }, &FilelistApi::handleGetDirectoryDownloads);
	handler(Access::DOWNLOAD, METHOD_POST, { Param::exact("directory_downloads") }, &FilelistApi::handlePostDirectoryDownload);
	handler(Access::DOWNLOAD, METHOD_GET, { Param::exact("directory_downloads"), Param::number("id_param") }, &FilelistApi::handleGetDirectoryDownload);
	handler(Access::DOWNLOAD, METHOD_DELETE, { Param::exact("directory_downloads"), Param::number("id_param") }, &FilelistApi::handleDeleteDirectoryDownload);

	handler(Access::QUEUE_EDIT, METHOD_POST, { Param::exact("match_queue") }, &FilelistApi::handleMatchQueue);

	handler(Access::FILELISTS_VIEW, METHOD_GET, { Param::base32("id_param") }, &FilelistApi::handleGetList);
	handler(Access::FILELISTS_EDIT, METHOD_DELETE, { Param::base32("id_param") }, &FilelistApi::handleDeleteList);
	handler(Access::ANY, METHOD_FORWARD, { Param::base32("id_param") }, &FilelistApi::handleForward);

	auto& service = getService();
	service.addListener(this);
	for(const auto& entry: service.getEntries()) {
		addChild(entry);
	}
}

FilelistApi::~FilelistApi() {
	getService().removeListener(this);

	std::map<std::string, FilelistSessionApi::Ptr> old;
	{
		std::lock_guard<std::mutex> l(childMutex);
		old.swap(children);
	}
}

FilelistService& FilelistApi::getService() const noexcept {
	return session->getServer()->getFilelists();
}

json FilelistApi::serializeState(const FilelistEntry::Ptr& entry) {
	const auto state = entry->getState();
	const char* id = "download_pending";
	switch(state) {
	case FilelistEntry::STATE_PENDING: id = "download_pending"; break;
	case FilelistEntry::STATE_DOWNLOADING: id = "downloading"; break;
	case FilelistEntry::STATE_FAILED: id = "download_failed"; break;
	case FilelistEntry::STATE_LOADING: id = "loading"; break;
	case FilelistEntry::STATE_LOADED: id = "loaded"; break;
	}

	json ret = { { "id", id }, { "str", entry->getStateText() } };
	if(state != FilelistEntry::STATE_LOADING && state != FilelistEntry::STATE_LOADED) {
		ret["time_finished"] = 0;
	}
	return ret;
}

json FilelistApi::serializeLocation(const FilelistEntry::Ptr& entry) {
	const auto location = entry->getLocation();
	if(!location || !location->directory) {
		return nullptr;
	}

	return Serializer::serializeItem(location->directory, FilelistUtils::propertyHandler);
}

json FilelistApi::serializeList(const FilelistEntry::Ptr& entry) {
	const auto user = entry->getUser();
	int64_t totalSize = entry->getTotalSize();
	int64_t totalFiles = entry->getTotalFiles();
	if(entry->isPartial()) {
		partialTotals(entry, totalSize, totalFiles);
	}

	return {
		{ "id", entry->getId() },
		{ "user", UserUtils::serializeHintedUser(user.user, user.hint) },
		{ "state", serializeState(entry) },
		{ "location", serializeLocation(entry) },
		{ "partial_list", entry->isPartial() },
		{ "total_files", totalFiles },
		{ "total_size", totalSize },
		{ "read", entry->isRead() },
		{ "share_profile", entry->isOwn() ? ShareProfileApi::serializeProfileSimple() : json() }
	};
}

json FilelistApi::serializeDirectoryDownload(const FilelistDirectoryDownload::Ptr& download) {
	return {
		{ "id", download->id },
		{ "user", UserUtils::serializeHintedUser(download->user.user, download->user.hint) },
		{ "target_name", download->targetName },
		{ "target_directory", download->targetDirectory },
		{ "priority", serializePriority(download->priority) },
		{ "list_path", download->listPath },
		{ "state", downloadStateId(download->state) },
		{ "queue_info", download->state == FilelistDirectoryDownload::STATE_QUEUED ? emptyBundleResult(download->error) : json() },
		{ "error", download->error }
	};
}

FilelistSessionApi::Ptr FilelistApi::findChild(const std::string& cid) const {
	std::lock_guard<std::mutex> l(childMutex);
	auto i = children.find(cid);
	return i == children.end() ? nullptr : i->second;
}

FilelistSessionApi::Ptr FilelistApi::addChild(const FilelistEntry::Ptr& entry) {
	if(auto existing = findChild(entry->getId())) {
		return existing;
	}

	auto child = std::make_shared<FilelistSessionApi>(this, entry);
	std::lock_guard<std::mutex> l(childMutex);
	return children.emplace(entry->getId(), child).first->second;
}

void FilelistApi::removeChild(const std::string& cid) {
	FilelistSessionApi::Ptr old;
	{
		std::lock_guard<std::mutex> l(childMutex);
		auto i = children.find(cid);
		if(i == children.end()) {
			return;
		}

		old = i->second;
		children.erase(i);
	}
	// The child goes away here, outside the lock.
}

FilelistSessionApi::Ptr FilelistApi::getChild(ApiRequest& request) {
	const auto& cid = request.getStringParam("id_param");
	auto child = findChild(cid);
	if(!child) {
		if(auto entry = getService().find(cid)) {
			child = addChild(entry);
		}
	}

	if(!child) {
		throw RequestException(status::not_found, "Filelist " + cid + " was not found");
	}
	return child;
}

void FilelistApi::postToChild(const FilelistEntry::Ptr& entry, std::function<void (FilelistSessionApi&)> f) {
	strand.post([this, entry, f = std::move(f)] {
		if(auto child = findChild(entry->getId())) {
			f(*child);
		}
	});
}

int FilelistApi::handleGetLists(ApiRequest& request) {
	auto list = json::array();
	for(const auto& e: getService().getEntries()) {
		list.push_back(serializeList(e));
	}

	request.setResponseBody(list);
	return status::ok;
}

int FilelistApi::handlePostList(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto source = UserUtils::readUser(body);
	const auto directory = readAdcDirectory(body, "directory", false);

	return answerFromCore(request, [this, keep = request.getSession(), source, directory]() -> json {
		FilelistEntry::Ptr entry;
		try {
			entry = getService().open(HintedUser(source.user, source.hubUrl), directory);
		} catch(const Exception& e) {
			throw RequestException(status::bad_request, e.getError());
		}

		if(!entry) {
			throw RequestException(status::conflict, "Filelist from this user is open already");
		}
		return serializeList(entry);
	});
}

int FilelistApi::handleOwnList(ApiRequest& request) {
	return answerFromCore(request, [this, keep = request.getSession()]() -> json {
		FilelistEntry::Ptr entry;
		try {
			entry = getService().openOwn();
		} catch(const Exception& e) {
			throw RequestException(status::bad_request, e.getError());
		}

		if(!entry) {
			throw RequestException(status::conflict, "Own filelist is open already");
		}
		return serializeList(entry);
	});
}

int FilelistApi::handleGetList(ApiRequest& request) {
	request.setResponseBody(serializeList(getChild(request)->getEntry()));
	return status::ok;
}

int FilelistApi::handleDeleteList(ApiRequest& request) {
	const auto cid = getChild(request)->getEntry()->getId();
	return answerFromCore(request, [this, keep = request.getSession(), cid]() -> json {
		getService().close(cid);
		return nullptr;
	});
}

int FilelistApi::handleForward(ApiRequest& request) {
	auto child = getChild(request);
	request.popParam();
	return child->handleRequest(request);
}

int FilelistApi::handleMatchQueue(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto source = UserUtils::readUser(body);
	const auto directory = readAdcDirectory(body, "directory", false);

	return answerFromCore(request, [this, keep = request.getSession(), source, directory]() -> json {
		try {
			getService().matchQueue(HintedUser(source.user, source.hubUrl), directory);
		} catch(const Exception& e) {
			throw RequestException(status::bad_request, e.getError());
		}
		return nullptr;
	});
}

int FilelistApi::handleGetDirectoryDownloads(ApiRequest& request) {
	auto list = json::array();
	for(const auto& d: getService().getDirectoryDownloads()) {
		list.push_back(serializeDirectoryDownload(d));
	}

	request.setResponseBody(list);
	return status::ok;
}

int FilelistApi::handlePostDirectoryDownload(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto listPath = readAdcDirectory(body, "list_path", true);
	const auto source = UserUtils::readUser(body);

	const auto targetDirectory = readTargetDirectory(body, request.getSession().get());
	const auto targetName = readTargetName(body, lastDirectory(listPath));
	const auto priority = readPriority(body);

	return answerFromCore(request, [this, keep = request.getSession(), source, listPath, targetName, targetDirectory, priority]() -> json {
		try {
			auto download = getService().addDirectoryDownload(HintedUser(source.user, source.hubUrl), listPath, targetName, targetDirectory, priority < 0 ? 4 : priority);
			return serializeDirectoryDownload(download);
		} catch(const Exception& e) {
			throw RequestException(status::bad_request, e.getError());
		}
	});
}

int FilelistApi::handleGetDirectoryDownload(ApiRequest& request) {
	const auto id = request.getStringParam("id_param");
	auto download = getService().findDirectoryDownload(static_cast<uint32_t>(std::stoull(id)));
	if(!download) {
		throw RequestException(status::not_found, "Directory download " + id + " was not found");
	}

	request.setResponseBody(serializeDirectoryDownload(download));
	return status::ok;
}

int FilelistApi::handleDeleteDirectoryDownload(ApiRequest& request) {
	const auto id = request.getStringParam("id_param");
	const auto token = static_cast<uint32_t>(std::stoull(id));
	if(!getService().findDirectoryDownload(token)) {
		throw RequestException(status::not_found, "Directory download " + id + " was not found");
	}

	return answerFromCore(request, [this, keep = request.getSession(), token]() -> json {
		getService().cancelDirectoryDownload(token);
		return nullptr;
	});
}

// ---- Events ----------------------------------------------------------------------------------------

void FilelistApi::on(FilelistServiceListener::EntryCreated, const FilelistEntry::Ptr& entry) noexcept {
	strand.post([this, entry] {
		addChild(entry);
		maybeSend("filelist_created", [&] { return serializeList(entry); });
	});
}

void FilelistApi::on(FilelistServiceListener::EntryClosed, const FilelistEntry::Ptr& entry) noexcept {
	strand.post([this, entry] {
		removeChild(entry->getId());
		maybeSend("filelist_removed", [&] { return json({ { "id", entry->getId() } }); });
	});
}

void FilelistApi::on(FilelistServiceListener::EntryUpdated, const FilelistEntry::Ptr& entry, const std::set<std::string>& fields) noexcept {
	postToChild(entry, [fields](FilelistSessionApi& c) { c.onUpdated(fields); });
}

void FilelistApi::on(FilelistServiceListener::LocationChanged, const FilelistEntry::Ptr& entry) noexcept {
	postToChild(entry, [](FilelistSessionApi& c) { c.onLocationChanged(); });
}

void FilelistApi::on(FilelistServiceListener::DirectoryDownloadAdded, const FilelistDirectoryDownload::Ptr& download) noexcept {
	strand.post([this, download] {
		maybeSend("filelist_directory_download_added", [&] { return serializeDirectoryDownload(download); });
	});
}

void FilelistApi::on(FilelistServiceListener::DirectoryDownloadRemoved, const FilelistDirectoryDownload::Ptr& download) noexcept {
	strand.post([this, download] {
		maybeSend("filelist_directory_download_removed", [&] { return serializeDirectoryDownload(download); });
	});
}

void FilelistApi::on(FilelistServiceListener::DirectoryDownloadProcessed, const FilelistDirectoryDownload::Ptr& download) noexcept {
	strand.post([this, download] {
		maybeSend("filelist_directory_download_processed", [&] {
			return json({
				{ "directory_download", serializeDirectoryDownload(download) },
				{ "result", emptyBundleResult(download->error) }
			});
		});
	});
}

void FilelistApi::on(FilelistServiceListener::DirectoryDownloadFailed, const FilelistDirectoryDownload::Ptr& download, const std::string& error) noexcept {
	strand.post([this, download, error] {
		maybeSend("filelist_directory_download_failed", [&] {
			return json({
				{ "directory_download", serializeDirectoryDownload(download) },
				{ "error", error }
			});
		});
	});
}

}
}
