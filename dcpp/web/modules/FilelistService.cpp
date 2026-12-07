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

FilelistEntry::FilelistEntry(const HintedUser& user, bool own, std::function<int (const TTHValue&)> dupeFinder) :
	id(user.user->getCID().toBase32()), own(own), dupeFinder(std::move(dupeFinder)), user(user)
{
	if(own) {
		state = STATE_LOADING;
		stateText = "Parsing data";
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

	for(auto d: dir->directories) {
		const auto path = adcPath + d->getName() + "/";
		auto item = std::make_shared<FilelistItem>(unique(tokenOf(path)), d->getName(), path, true);
		item->size = d->getTotalSize();
		item->date = d->getRemoteDate();
		item->complete = d->getComplete();
		item->files = static_cast<int>(d->getFileCount());
		item->directories = static_cast<int>(d->directories.size());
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
	here->size = dir->getTotalSize();
	here->date = dir->getRemoteDate();
	here->complete = dir->getComplete();
	here->files = static_cast<int>(dir->getFileCount());
	here->directories = static_cast<int>(dir->directories.size());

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
	});
	entry->setInitialDirectory(directory);

	{
		std::lock_guard<std::mutex> l(mutex);
		if(!entries.emplace(entry->getId(), entry).second) {
			return nullptr;
		}
	}

	try {
		// A whole list: nothing is shown on this computer for it, and the folders are read from memory afterwards.
		qm->addList(user, 0);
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

	const auto path = sm->getListFile(Util::emptyString);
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

	fire(FilelistServiceListener::EntryClosed(), entry);
	return true;
}

bool FilelistService::changeDirectory(const FilelistEntry::Ptr& entry, const std::string& adcPath, bool reload) {
	(void)reload;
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
		if(download->state != FilelistDirectoryDownload::STATE_PENDING) {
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
	if(!qi->isSet(QueueItem::FLAG_USER_LIST) || qi->isSet(QueueItem::FLAG_PARTIAL_LIST)) {
		return nullptr;
	}

	const auto user = DirectoryListing::getUserFromFilename(qi->getTarget());
	if(!user) {
		return nullptr;
	}

	auto entry = find(user->getCID().toBase32());
	if(!entry || entry->isOwn()) {
		return nullptr;
	}
	return entry;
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
