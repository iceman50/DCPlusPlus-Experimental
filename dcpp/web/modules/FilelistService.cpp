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
#include <dcpp/web/modules/FilelistService.h>

#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/filelist/DirectoryListing.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/queue/QueueManager.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/modules/DownloadUtils.h>
#include <dcpp/web/modules/QueueService.h>
#include <dcpp/web/modules/SearchService.h>
#include <dcpp/web/server/Timer.h>

#include <algorithm>

namespace dcpp {
namespace web {

namespace {

/** The id of an item in the API: a number made of its path, so a folder keeps its id when it is read again. */
uint32_t tokenOf(const std::string& adcPath) {
	uint32_t hash = 2166136261u;
	for(unsigned char c: Text::toLower(adcPath)) {
		hash = (hash ^ c) * 16777619u;
	}
	return hash == 0 ? 1 : hash;
}

std::string withSlash(std::string path) {
	if(path.empty() || path.front() != '/') {
		path.insert(path.begin(), '/');
	}
	if(path.back() != '/') {
		path += '/';
	}
	return path;
}

DirectoryListing::Directory* findDirectory(DirectoryListing::Directory* root, const std::string& adcPath) {
	auto current = root;
	size_t pos = 0;
	while(pos < adcPath.size()) {
		if(adcPath[pos] == '/') {
			++pos;
			continue;
		}

		auto end = adcPath.find('/', pos);
		if(end == std::string::npos) {
			end = adcPath.size();
		}
		const auto name = adcPath.substr(pos, end - pos);

		DirectoryListing::Directory* next = nullptr;
		for(auto d: current->directories) {
			if(Util::stricmp(d->getName(), name) == 0) {
				next = d;
				break;
			}
		}
		if(!next) {
			return nullptr;
		}
		current = next;
		pos = end;
	}
	return current;
}

}

// ---- FilelistEntry ---------------------------------------------------------------------------------

FilelistEntry::FilelistEntry(const HintedUser& user, bool own, std::function<int (const TTHValue&)> dupeFinder, bool partial) :
	id(user.user->getCID().toBase32()), own(own), partial(partial && !own), dupeFinder(std::move(dupeFinder)), user(user)
{
	if(own) {
		state = STATE_LOADING;
		stateText = "Parsing data";
	}

	if(this->partial) {
		// What the user sends is merged into this.
		list = std::make_unique<DirectoryListing>(user);
	}
}

FilelistEntry::~FilelistEntry() {
}

HintedUser FilelistEntry::getUser() const {
	std::lock_guard<std::mutex> l(mutex);
	return user;
}

void FilelistEntry::setUser(const HintedUser& value) {
	std::lock_guard<std::mutex> l(mutex);
	user = value;
}

FilelistEntry::State FilelistEntry::getState() const {
	std::lock_guard<std::mutex> l(mutex);
	return state;
}

std::string FilelistEntry::getStateText() const {
	std::lock_guard<std::mutex> l(mutex);
	return stateText;
}

time_t FilelistEntry::getTimeFinished() const {
	std::lock_guard<std::mutex> l(mutex);
	return timeFinished;
}

bool FilelistEntry::setState(State value, const std::string& text) {
	std::lock_guard<std::mutex> l(mutex);
	if(state == value && stateText == text) {
		return false;
	}

	state = value;
	stateText = text;
	if(value == STATE_LOADING || value == STATE_LOADED) {
		if(timeFinished == 0) {
			timeFinished = static_cast<time_t>(GET_TIME());
		}
	}
	return true;
}

bool FilelistEntry::isRead() const {
	std::lock_guard<std::mutex> l(mutex);
	return read;
}

bool FilelistEntry::setRead(bool value) {
	std::lock_guard<std::mutex> l(mutex);
	if(read == value) {
		return false;
	}
	read = value;
	return true;
}

std::string FilelistEntry::getTarget() const {
	std::lock_guard<std::mutex> l(mutex);
	return target;
}

void FilelistEntry::setTarget(const std::string& value) {
	std::lock_guard<std::mutex> l(mutex);
	target = value;
}

std::string FilelistEntry::getInitialDirectory() const {
	std::lock_guard<std::mutex> l(mutex);
	return initialDirectory;
}

void FilelistEntry::setInitialDirectory(const std::string& path) {
	std::lock_guard<std::mutex> l(mutex);
	initialDirectory = withSlash(path);
}

bool FilelistEntry::hasLocation() const {
	std::lock_guard<std::mutex> l(mutex);
	return location.has_value();
}

std::optional<FilelistEntry::Location> FilelistEntry::getLocation() const {
	std::lock_guard<std::mutex> l(mutex);
	return location;
}

std::vector<FilelistItem::Ptr> FilelistEntry::getItems() const {
	std::lock_guard<std::mutex> l(mutex);
	return items;
}

FilelistItem::Ptr FilelistEntry::findItem(uint32_t token) const {
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& i: items) {
		if(i->getToken() == token) {
			return i;
		}
	}
	if(location && location->directory && location->directory->getToken() == token) {
		return location->directory;
	}
	return nullptr;
}

int64_t FilelistEntry::getTotalSize() const {
	std::lock_guard<std::mutex> l(mutex);
	return totalSize;
}

int FilelistEntry::getTotalFiles() const {
	std::lock_guard<std::mutex> l(mutex);
	return totalFiles;
}

void FilelistEntry::load(const std::string& path) {
	auto fresh = std::make_unique<DirectoryListing>(getUser());
	fresh->loadFile(path);

	std::lock_guard<std::mutex> ll(listMutex);
	list = std::move(fresh);
	{
		std::lock_guard<std::mutex> l(mutex);
		totalSize = list->getTotalSize();
		totalFiles = static_cast<int>(list->getTotalFileCount());
	}

	if(!showDirectoryUnsafe(getInitialDirectory())) {
		showDirectoryUnsafe("/");
	}
}

bool FilelistEntry::changeDirectory(const std::string& adcPath) {
	std::lock_guard<std::mutex> ll(listMutex);
	if(!list) {
		return false;
	}
	return showDirectoryUnsafe(withSlash(adcPath));
}

bool FilelistEntry::showDirectoryUnsafe(const std::string& adcPath) {
	auto dir = findDirectory(list->getRoot(), adcPath);
	if(!dir) {
		return false;
	}

	const bool release = !dir->areFilesLoaded();
	dir->ensureFiles();

	std::vector<FilelistItem::Ptr> fresh;
	fresh.reserve(dir->directories.size() + dir->files.size());
	std::set<uint32_t> used;
	const auto unique = [&used](uint32_t token) {
		while(!used.insert(token).second) {
			++token;
		}
		return token;
	};

	// A folder of a partial list that is not read yet (or not read to its end) is described by what the user said
	// about it: what is in memory is only a part.
	const auto describe = [this](DirectoryListing::Directory* d, FilelistItem& item) {
		item.size = d->getTotalSize();
		item.files = static_cast<int>(d->getFileCount());
		item.directories = static_cast<int>(d->directories.size());
		if(partial) {
			if(d->getRemoteSize() > item.size) {
				item.size = d->getRemoteSize();
			}
			if(!d->getComplete()) {
				item.files = std::max(item.files, d->getRemoteFiles());
				item.directories = std::max(item.directories, d->getRemoteDirectories());
			}
		}
		item.date = d->getRemoteDate();
		item.complete = d->getComplete();
	};

	for(auto d: dir->directories) {
		const auto path = adcPath + d->getName() + "/";
		auto item = std::make_shared<FilelistItem>(unique(tokenOf(path)), d->getName(), path, true);
		describe(d, *item);
		fresh.push_back(item);
	}

	for(auto f: dir->files) {
		const auto path = adcPath + f->getName();
		auto item = std::make_shared<FilelistItem>(unique(tokenOf(path)), f->getName(), path, false);
		item->size = f->getSize();
		item->date = f->getRemoteDate();
		item->tth = f->getTTH();
		item->dupe = own || !dupeFinder ? 0 : dupeFinder(f->getTTH());
		fresh.push_back(item);
	}

	auto here = std::make_shared<FilelistItem>(tokenOf(adcPath), adcPath == "/" ? std::string("/") : dir->getName(), adcPath, true);
	describe(dir, *here);

	if(release) {
		dir->releaseFiles();
	}

	std::lock_guard<std::mutex> l(mutex);
	items = std::move(fresh);
	location = Location { adcPath, here };
	return true;
}

bool FilelistEntry::download(const std::string& adcPath, const std::string& targetFolder, bool highPriority, bool& waitsForList) {
	std::lock_guard<std::mutex> ll(listMutex);
	waitsForList = false;
	if(!list) {
		return false;
	}

	auto dir = findDirectory(list->getRoot(), withSlash(adcPath));
	if(!dir) {
		return false;
	}

	waitsForList = !dir->isCompleteRecursive() && list->getUser().user != ClientManager::getInstance()->getMe();
	list->download(dir, targetFolder, highPriority);
	return true;
}

// ---- Partial lists ---------------------------------------------------------------------------------

namespace {

std::string requestKey(const std::string& adcPath) {
	return Text::toLower(withSlash(adcPath));
}

}

FilelistEntry::DirectoryStatus FilelistEntry::showDirectory(const std::string& adcPath) {
	std::lock_guard<std::mutex> ll(listMutex);
	if(!list) {
		return DIRECTORY_MISSING;
	}

	const auto path = withSlash(adcPath);
	auto dir = findDirectory(list->getRoot(), path);
	if(!dir || !showDirectoryUnsafe(path)) {
		return DIRECTORY_MISSING;
	}
	return dir->getComplete() ? DIRECTORY_COMPLETE : DIRECTORY_INCOMPLETE;
}

FilelistEntry::PartialUpdate FilelistEntry::mergePartial(const std::string& xml) {
	std::lock_guard<std::mutex> ll(listMutex);
	if(!list) {
		throw Exception("The file list is not open");
	}

	const auto base = withSlash(list->updateXML(xml));

	PartialUpdate result;
	const auto wantedPath = getWanted();
	std::string shownPath;
	{
		std::lock_guard<std::mutex> l(mutex);
		if(location) {
			shownPath = location->path;
		}
	}

	if(!wantedPath.empty()) {
		auto dir = findDirectory(list->getRoot(), wantedPath);
		if(dir && (Util::stricmp(wantedPath, base) == 0 || dir->getComplete())) {
			if(showDirectoryUnsafe(wantedPath)) {
				result.shown = true;
				setWanted(Util::emptyString);
			}
		} else {
			result.missing = wantedPath;
		}
	} else if(shownPath.size() >= base.size() && Util::strnicmp(shownPath.c_str(), base.c_str(), base.size()) == 0) {
		// What arrived is the folder that is shown, or one above it: show what it brought.
		result.shown = showDirectoryUnsafe(shownPath);
	}

	return result;
}

void FilelistEntry::addRequest(const std::string& adcPath, const std::string& target) {
	std::lock_guard<std::mutex> l(mutex);
	requests[requestKey(adcPath)] = target;
}

bool FilelistEntry::finishRequest(const std::string& adcPath) {
	std::lock_guard<std::mutex> l(mutex);
	return requests.erase(requestKey(adcPath)) > 0;
}

std::string FilelistEntry::finishRequestByTarget(const std::string& target) {
	std::lock_guard<std::mutex> l(mutex);
	for(auto i = requests.begin(); i != requests.end(); ++i) {
		if(Util::stricmp(i->second, target) == 0) {
			auto path = i->first;
			requests.erase(i);
			return path;
		}
	}
	return Util::emptyString;
}

bool FilelistEntry::hasRequest(const std::string& adcPath) const {
	std::lock_guard<std::mutex> l(mutex);
	return requests.count(requestKey(adcPath)) > 0;
}

bool FilelistEntry::hasRequests() const {
	std::lock_guard<std::mutex> l(mutex);
	return !requests.empty();
}

std::vector<std::string> FilelistEntry::getRequestTargets() const {
	std::lock_guard<std::mutex> l(mutex);
	std::vector<std::string> ret;
	for(const auto& r: requests) {
		ret.push_back(r.second);
	}
	return ret;
}

std::string FilelistEntry::getWanted() const {
	std::lock_guard<std::mutex> l(mutex);
	return wanted;
}

void FilelistEntry::setWanted(const std::string& adcPath) {
	std::lock_guard<std::mutex> l(mutex);
	wanted = adcPath.empty() ? adcPath : withSlash(adcPath);
}

// ---- FilelistService -------------------------------------------------------------------------------

FilelistService::FilelistService(WebServerManager* server) : server(server) {
}

FilelistService::~FilelistService() {
	stop();
}

void FilelistService::start() {
	if(running.exchange(true)) {
		return;
	}

	if(auto qm = QueueManager::getInstance()) {
		qm->addListener(this);
		listening = true;
	}

	timer = server->createTimer([this] { tick(); }, 1000);
	timer->start(false);
}

void FilelistService::stop() {
	if(!running.exchange(false)) {
		return;
	}

	if(timer) {
		timer->stop(true);
		timer.reset();
	}

	if(listening) {
		if(auto qm = QueueManager::getInstance()) {
			qm->removeListener(this);
		}
		listening = false;
	}

	std::map<std::string, FilelistEntry::Ptr> old;
	{
		std::lock_guard<std::mutex> l(mutex);
		old.swap(entries);
		downloads.clear();
	}
}

std::vector<FilelistEntry::Ptr> FilelistService::getEntries() const {
	std::lock_guard<std::mutex> l(mutex);
	std::vector<FilelistEntry::Ptr> ret;
	ret.reserve(entries.size());
	for(const auto& e: entries) {
		ret.push_back(e.second);
	}
	return ret;
}

FilelistEntry::Ptr FilelistService::find(const std::string& cid) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = entries.find(cid);
	return i == entries.end() ? nullptr : i->second;
}

FilelistEntry::Ptr FilelistService::open(const HintedUser& user, const std::string& directory) {
	if(!user.user) {
		throw Exception("A user is required");
	}
	if(user.user == ClientManager::getInstance()->getMe()) {
		throw Exception("Use the own file list for the files you share");
	}

	auto qm = QueueManager::getInstance();
	if(!qm) {
		throw Exception("The queue is not available");
	}

	// A user of an ADC hub is asked for a folder at a time; the list of an NMDC user is downloaded whole.
	const bool partial = !user.user->isNMDC();
	auto entry = std::make_shared<FilelistEntry>(user, false, [this](const TTHValue& tth) {
		bool inShare = false;
		if(auto sm = ShareManager::getInstance()) {
			inShare = sm->isTTHShared(tth);
		}

		const bool inQueue = !server->getQueue().findFiles(tth).empty();
		if(inShare && inQueue) {
			return static_cast<int>(SEARCH_DUPE_SHARE_QUEUE);
		}
		return static_cast<int>(inShare ? SEARCH_DUPE_SHARE_FULL : (inQueue ? SEARCH_DUPE_QUEUE_FULL : SEARCH_DUPE_NONE));
	}, partial);
	entry->setInitialDirectory(directory);
	if(partial) {
		entry->setWanted(directory);
	}

	{
		std::lock_guard<std::mutex> l(mutex);
		if(!entries.emplace(entry->getId(), entry).second) {
			return nullptr;
		}
	}

	try {
		if(partial) {
			// Nothing is shown on this computer for it; the answer comes to this service.
			requestDirectory(entry, entry->getInitialDirectory());
		} else {
			// A whole list: the folders are read from memory afterwards.
			qm->addList(user, 0);
		}
	} catch(...) {
		std::lock_guard<std::mutex> l(mutex);
		entries.erase(entry->getId());
		throw;
	}

	fire(FilelistServiceListener::EntryCreated(), entry);
	return entry;
}

FilelistEntry::Ptr FilelistService::openOwn() {
	auto sm = ShareManager::getInstance();
	if(!sm) {
		throw Exception("The share is not available");
	}

	// Everything that is shared, not what the users of some hub get.
	const auto path = sm->getOwnListFile();
	if(path.empty()) {
		throw Exception("The file list of the share is not available");
	}

	const HintedUser me(ClientManager::getInstance()->getMe(), Util::emptyString);
	auto entry = std::make_shared<FilelistEntry>(me, true, nullptr);
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!entries.emplace(entry->getId(), entry).second) {
			return nullptr;
		}
	}

	fire(FilelistServiceListener::EntryCreated(), entry);
	startLoading(entry, path);
	return entry;
}

bool FilelistService::close(const std::string& cid) {
	FilelistEntry::Ptr entry;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = entries.find(cid);
		if(i == entries.end()) {
			return false;
		}

		entry = i->second;
		entries.erase(i);
	}

	const auto state = entry->getState();
	if((state == FilelistEntry::STATE_PENDING || state == FilelistEntry::STATE_DOWNLOADING) && !entry->getTarget().empty()) {
		if(auto qm = QueueManager::getInstance()) {
			qm->remove(entry->getTarget());
		}
	}

	// The folders of a partial list that are still asked for are not wanted any more.
	if(entry->isPartial()) {
		if(auto qm = QueueManager::getInstance()) {
			for(const auto& target: entry->getRequestTargets()) {
				qm->remove(target);
			}
		}
	}

	fire(FilelistServiceListener::EntryClosed(), entry);
	return true;
}

bool FilelistService::changeDirectory(const FilelistEntry::Ptr& entry, const std::string& adcPath, bool reload) {
	if(entry->isPartial()) {
		const auto path = withSlash(adcPath);
		if(!entry->hasLocation()) {
			// The first folder has not come yet. It stays the one to show, or this one replaces it.
			entry->setInitialDirectory(path);
			entry->setWanted(path);
			if(!entry->hasRequest(path)) {
				requestDirectory(entry, path);
			}
			return true;
		}

		const auto status = entry->showDirectory(path);
		if(status != FilelistEntry::DIRECTORY_MISSING) {
			// Show what is known of the folder now; the rest follows when the user has sent it.
			entry->setWanted(Util::emptyString);
			updated(entry, { "location" });
			fire(FilelistServiceListener::LocationChanged(), entry);
		} else {
			entry->setWanted(path);
		}

		if(status != FilelistEntry::DIRECTORY_COMPLETE || reload) {
			try {
				requestDirectory(entry, path);
			} catch(...) {
				if(status == FilelistEntry::DIRECTORY_MISSING) {
					entry->setWanted(Util::emptyString);
				}
				throw;
			}
			updatePartialState(entry);
		}
		return true;
	}

	if(!entry->isLoaded()) {
		// It is shown when the list has been read.
		entry->setInitialDirectory(adcPath);
		return true;
	}

	if(!entry->changeDirectory(adcPath)) {
		return false;
	}

	updated(entry, { "location" });
	fire(FilelistServiceListener::LocationChanged(), entry);
	return true;
}

bool FilelistService::setRead(const FilelistEntry::Ptr& entry) {
	if(entry->setRead(true)) {
		updated(entry, { "read" });
	}
	return true;
}

void FilelistService::changeHub(const FilelistEntry::Ptr& entry, const std::string& hubUrl) {
	auto user = entry->getUser();
	if(user.hint == hubUrl) {
		return;
	}

	entry->setUser(HintedUser(user.user, hubUrl));
	updated(entry, { "user" });
}

void FilelistService::matchQueue(const HintedUser& user, const std::string&) {
	auto qm = QueueManager::getInstance();
	if(!qm) {
		throw Exception("The queue is not available");
	}

	if(!user.user || user.user == ClientManager::getInstance()->getMe()) {
		throw Exception("The queue can't be matched against your own files");
	}

	// The client matches a whole list whatever the folder, and logs how many files it matched.
	qm->addList(user, QueueItem::FLAG_MATCH_QUEUE);
}

void FilelistService::updated(const FilelistEntry::Ptr& entry, const std::set<std::string>& fields) {
	fire(FilelistServiceListener::EntryUpdated(), entry, fields);
}

void FilelistService::startLoading(const FilelistEntry::Ptr& entry, const std::string& path) {
	if(entry->setState(FilelistEntry::STATE_LOADING, "Parsing data")) {
		updated(entry, { "state" });
	}

	server->addAsyncTask([this, entry, path] {
		try {
			entry->load(path);
		} catch(const std::exception& e) {
			if(entry->setState(FilelistEntry::STATE_FAILED, std::string("Failed to read the file list: ") + e.what())) {
				updated(entry, { "state" });
			}
			return;
		}

		entry->setState(FilelistEntry::STATE_LOADED, "Loaded");
		updated(entry, { "state", "location" });
		fire(FilelistServiceListener::LocationChanged(), entry);
	});
}

// ---- Partial lists ---------------------------------------------------------------------------------

void FilelistService::requestDirectory(const FilelistEntry::Ptr& entry, const std::string& adcPath) {
	auto qm = QueueManager::getInstance();
	if(!qm) {
		throw Exception("The queue is not available");
	}

	const auto path = withSlash(adcPath);
	if(entry->hasRequest(path)) {
		return;
	}

	const auto user = entry->getUser();
	if(entry->hasLocation() && !user.user->isOnline()) {
		throw Exception("The user is offline");
	}

	// The request is known before it is queued, so an answer that comes at once is recognized.
	const auto nmdcPath = Util::toNmdcFile(path);
	entry->addRequest(path, qm->getPartialListTarget(user, nmdcPath));
	try {
		qm->addList(user, QueueItem::FLAG_PARTIAL_LIST | QueueItem::FLAG_BACKGROUND_LIST, nmdcPath);
	} catch(...) {
		entry->finishRequest(path);
		throw;
	}
}

bool FilelistService::setPartialState(const FilelistEntry::Ptr& entry) {
	if(!entry->hasLocation()) {
		return false;
	}

	const bool busy = entry->hasRequests();
	return entry->setState(busy ? FilelistEntry::STATE_LOADING : FilelistEntry::STATE_LOADED, busy ? "Loading directory" : "Loaded");
}

void FilelistService::updatePartialState(const FilelistEntry::Ptr& entry) {
	if(setPartialState(entry)) {
		updated(entry, { "state" });
	}
}

void FilelistService::requestFailed(const FilelistEntry::Ptr& entry, const std::string& error) {
	if(!entry->hasLocation()) {
		// Not even the first folder came: there is nothing to show (unless another folder is on its way).
		if(entry->hasRequests()) {
			return;
		}
		if(entry->setState(FilelistEntry::STATE_FAILED, error)) {
			updated(entry, { "state" });
		}
		return;
	}

	updatePartialState(entry);
}

void FilelistService::processPartialList(const FilelistEntry::Ptr& entry, const std::string& xml) {
	if(!entry->hasLocation() && entry->setState(FilelistEntry::STATE_LOADING, "Parsing data")) {
		updated(entry, { "state" });
	}

	FilelistEntry::PartialUpdate result;
	try {
		result = entry->mergePartial(xml);
	} catch(const std::exception& e) {
		entry->setWanted(Util::emptyString);
		requestFailed(entry, std::string("Failed to read the file list: ") + e.what());
		return;
	}

	if(!result.missing.empty() && !entry->hasRequest(result.missing)) {
		// The folder that is wanted is not the one that came (it was chosen meanwhile): ask for it too.
		server->runOnCore([this, entry, missing = result.missing] {
			// Closed meanwhile (or the web server stopped): nobody would take the answer.
			if(!running || find(entry->getId()) != entry) {
				return;
			}
			try {
				requestDirectory(entry, missing);
			} catch(const std::exception& e) {
				entry->setWanted(Util::emptyString);
				requestFailed(entry, e.what());
				return;
			}
			updatePartialState(entry);
		});
	}

	if(result.shown) {
		std::set<std::string> fields = { "location" };
		if(setPartialState(entry)) {
			fields.insert("state");
		}
		updated(entry, fields);
		fire(FilelistServiceListener::LocationChanged(), entry);
	} else {
		updatePartialState(entry);
	}
}

// ---- Directory downloads ---------------------------------------------------------------------------

std::vector<FilelistDirectoryDownload::Ptr> FilelistService::getDirectoryDownloads() const {
	std::lock_guard<std::mutex> l(mutex);
	std::vector<FilelistDirectoryDownload::Ptr> ret;
	for(const auto& d: downloads) {
		ret.push_back(d.second);
	}
	return ret;
}

FilelistDirectoryDownload::Ptr FilelistService::findDirectoryDownload(uint32_t id) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = downloads.find(id);
	return i == downloads.end() ? nullptr : i->second;
}

FilelistDirectoryDownload::Ptr FilelistService::addDirectoryDownload(const HintedUser& user, const std::string& listPath,
	const std::string& targetName, const std::string& targetDirectory, int priority)
{
	auto qm = QueueManager::getInstance();
	if(!qm) {
		throw Exception("The queue is not available");
	}
	if(!user.user) {
		throw Exception("A user is required");
	}

	const auto path = withSlash(listPath);
	auto download = std::make_shared<FilelistDirectoryDownload>();
	download->id = nextDownload++;
	download->user = user;
	download->listPath = path;
	download->targetName = targetName;
	download->targetDirectory = targetDirectory;
	download->priority = priority;

	{
		std::lock_guard<std::mutex> l(mutex);
		for(const auto& d: downloads) {
			if(d.second->user.user == user.user && Util::stricmp(d.second->listPath, path) == 0) {
				throw Exception("This directory is queued for download already");
			}
		}
		downloads.emplace(download->id, download);
	}

	fire(FilelistServiceListener::DirectoryDownloadAdded(), download);

	try {
		bool waits = true;
		bool done = false;
		if(auto entry = find(user.user->getCID().toBase32())) {
			if(entry->isLoaded() && !entry->isOwn()) {
				done = entry->download(path, targetDirectory, priority >= 6, waits);
			}
		}

		if(!done) {
			qm->addDirectory(Util::toNmdcFile(path), user, targetDirectory, DownloadUtils::corePriority(priority));
			waits = true;
		}
		download->asked = true;

		if(!waits) {
			download->state = FilelistDirectoryDownload::STATE_QUEUED;
			fire(FilelistServiceListener::DirectoryDownloadProcessed(), download);
			removeDirectoryDownload(download);
		}
	} catch(const std::exception& e) {
		download->state = FilelistDirectoryDownload::STATE_FAILED;
		download->error = e.what();
		fire(FilelistServiceListener::DirectoryDownloadFailed(), download, download->error);
		removeDirectoryDownload(download);
		throw Exception(e.what());
	}

	return download;
}

bool FilelistService::cancelDirectoryDownload(uint32_t id) {
	auto download = findDirectoryDownload(id);
	if(!download) {
		return false;
	}

	if(auto qm = QueueManager::getInstance()) {
		qm->cancelDirectory(download->user.user, Util::toNmdcFile(download->listPath));
	}
	removeDirectoryDownload(download);
	return true;
}

void FilelistService::removeDirectoryDownload(const FilelistDirectoryDownload::Ptr& download) {
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!downloads.erase(download->id)) {
			return;
		}
	}
	fire(FilelistServiceListener::DirectoryDownloadRemoved(), download);
}

void FilelistService::tick() {
	auto qm = QueueManager::getInstance();
	if(!qm) {
		return;
	}

	// A folder that waits for a list is queued when the client has the list and no longer waits for it.
	for(const auto& download: getDirectoryDownloads()) {
		if(!download->asked || download->state != FilelistDirectoryDownload::STATE_PENDING) {
			continue;
		}

		if(!qm->isDirectoryPending(download->user.user, Util::toNmdcFile(download->listPath))) {
			download->state = FilelistDirectoryDownload::STATE_QUEUED;
			fire(FilelistServiceListener::DirectoryDownloadProcessed(), download);
			removeDirectoryDownload(download);
		}
	}
}

// ---- The queue's events ----------------------------------------------------------------------------

FilelistEntry::Ptr FilelistService::findForItem(const QueueItem* qi) const {
	if(!qi->isSet(QueueItem::FLAG_USER_LIST)) {
		return nullptr;
	}

	const bool partialItem = qi->isSet(QueueItem::FLAG_PARTIAL_LIST);
	UserPtr user;
	if(partialItem) {
		// What the web interface asked for; the name of such a request does not tell the user.
		if(!qi->isSet(QueueItem::FLAG_BACKGROUND_LIST) || qi->getSources().empty()) {
			return nullptr;
		}
		user = qi->getSources().front().getUser().user;
	} else {
		user = DirectoryListing::getUserFromFilename(qi->getTarget());
	}
	if(!user) {
		return nullptr;
	}

	// A list that is asked for a folder at a time takes no whole list, and the other way round.
	auto entry = find(user->getCID().toBase32());
	if(!entry || entry->isOwn() || entry->isPartial() != partialItem) {
		return nullptr;
	}
	return entry;
}

void FilelistService::on(QueueManagerListener::BackgroundPartialList, const HintedUser& user, const std::string& xml, const std::string& path) noexcept {
	if(!running || !user.user) {
		return;
	}

	auto entry = find(user.user->getCID().toBase32());
	if(!entry || !entry->isPartial() || !entry->finishRequest(Util::toAdcFile(path))) {
		return;
	}

	// The queue is waiting: the list is read elsewhere.
	server->addAsyncTask([this, entry, xml] {
		if(running && find(entry->getId()) == entry) {
			processPartialList(entry, xml);
		}
	});
}

void FilelistService::on(QueueManagerListener::Added, QueueItem* qi) noexcept {
	if(auto entry = findForItem(qi)) {
		entry->setTarget(qi->getTarget());
	}
}

void FilelistService::on(QueueManagerListener::Finished, QueueItem* qi, const std::string&, int64_t) noexcept {
	auto entry = findForItem(qi);
	if(!entry) {
		return;
	}

	const auto state = entry->getState();
	if(state != FilelistEntry::STATE_PENDING && state != FilelistEntry::STATE_DOWNLOADING) {
		return;
	}

	entry->setTarget(qi->getTarget());
	startLoading(entry, qi->getListName());
}

void FilelistService::on(QueueManagerListener::Removed, QueueItem* qi) noexcept {
	if(qi->isSet(QueueItem::FLAG_USER_LIST) && qi->isSet(QueueItem::FLAG_PARTIAL_LIST) && qi->isSet(QueueItem::FLAG_BACKGROUND_LIST)) {
		// A folder that was asked for and did not come (one that came was taken from the requests before this).
		for(const auto& partial: getEntries()) {
			if(!partial->isPartial()) {
				continue;
			}

			const auto path = partial->finishRequestByTarget(qi->getTarget());
			if(!path.empty()) {
				if(Util::stricmp(partial->getWanted(), path) == 0) {
					partial->setWanted(Util::emptyString);
				}
				requestFailed(partial, "The download was removed from the queue");
			}
		}
		return;
	}

	auto entry = findForItem(qi);
	if(!entry) {
		return;
	}

	const auto state = entry->getState();
	if(state == FilelistEntry::STATE_PENDING || state == FilelistEntry::STATE_DOWNLOADING) {
		if(entry->setState(FilelistEntry::STATE_FAILED, "The download was removed from the queue")) {
			updated(entry, { "state" });
		}
	}
}

void FilelistService::on(QueueManagerListener::StatusUpdated, QueueItem* qi) noexcept {
	auto entry = findForItem(qi);
	if(!entry) {
		return;
	}

	const auto state = entry->getState();
	if(state != FilelistEntry::STATE_PENDING && state != FilelistEntry::STATE_DOWNLOADING) {
		return;
	}

	const bool running = qi->isRunning();
	if(entry->setState(running ? FilelistEntry::STATE_DOWNLOADING : FilelistEntry::STATE_PENDING, running ? "Downloading" : "Download pending")) {
		updated(entry, { "state" });
	}
}

void FilelistService::on(QueueManagerListener::SourcesUpdated, QueueItem* qi) noexcept {
	on(QueueManagerListener::StatusUpdated(), qi);
}

}
}
