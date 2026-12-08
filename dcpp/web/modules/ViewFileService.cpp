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
#include <dcpp/web/modules/ViewFileService.h>

#include <dcpp/core/io/File.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/queue/QueueManager.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/web/WebServerManager.h>

namespace dcpp {
namespace web {

// ---- ViewFile --------------------------------------------------------------------------------------

ViewFile::ViewFile(const TTHValue& tth, const std::string& name, const std::string& path, int64_t size, bool text, bool local) :
	tth(tth), name(name), path(path), size(size), text(text), local(local), timeOpened(static_cast<time_t>(GET_TIME()))
{
	if(local) {
		status.state = STATE_DOWNLOADED;
		status.text = "Downloaded";
		status.timeFinished = timeOpened;
	} else {
		status.text = "Download pending";
	}
}

bool ViewFile::isRead() const {
	std::lock_guard<std::mutex> l(mutex);
	return read;
}

bool ViewFile::setRead(bool value) {
	std::lock_guard<std::mutex> l(mutex);
	if(read == value) {
		return false;
	}
	read = value;
	return true;
}

ViewFile::Status ViewFile::getStatus() const {
	std::lock_guard<std::mutex> l(mutex);
	return status;
}

bool ViewFile::setStatus(const Status& value) {
	std::lock_guard<std::mutex> l(mutex);
	if(status.state == value.state && status.text == value.text && status.timeFinished == value.timeFinished) {
		return false;
	}
	status = value;
	return true;
}

bool ViewFile::isContentReady() const {
	return local || getStatus().state == STATE_DOWNLOADED;
}

const char* ViewFile::stateId(State state) noexcept {
	switch(state) {
	case STATE_PENDING: return "download_pending";
	case STATE_DOWNLOADING: return "downloading";
	case STATE_DOWNLOADED: return "downloaded";
	case STATE_FAILED: return "download_failed";
	}
	return "download_pending";
}

// ---- ViewFileService -------------------------------------------------------------------------------

ViewFileService::ViewFileService(WebServerManager* server) : server(server) {
}

ViewFileService::~ViewFileService() {
	stop();
}

std::string ViewFileService::keyOf(const std::string& path) {
	return Text::toLower(path);
}

void ViewFileService::start() {
	if(running.exchange(true)) {
		return;
	}

	if(QueueManager::getInstance()) {
		QueueManager::getInstance()->addListener(this);
		listening = true;
	}
}

void ViewFileService::stop() {
	if(!running.exchange(false)) {
		return;
	}

	if(listening) {
		if(auto qm = QueueManager::getInstance()) {
			qm->removeListener(this);
		}
		listening = false;
	}

	std::vector<ViewFile::Ptr> left;
	{
		std::lock_guard<std::mutex> l(mutex);
		for(const auto& f: files) {
			left.push_back(f.second);
		}
		files.clear();
		byTarget.clear();
	}

	for(const auto& f: left) {
		if(!f->isLocal()) {
			// A download that is not over would otherwise stay in the queue with nobody to show it to.
			if(auto qm = QueueManager::getInstance()) {
				qm->remove(f->getPath());
			}
			File::deleteFile(f->getPath());
		}
	}
}

std::vector<ViewFile::Ptr> ViewFileService::getFiles() const {
	std::lock_guard<std::mutex> l(mutex);
	std::vector<ViewFile::Ptr> ret;
	ret.reserve(files.size());
	for(const auto& f: files) {
		ret.push_back(f.second);
	}

	// In the order they were opened.
	std::stable_sort(ret.begin(), ret.end(), [](const ViewFile::Ptr& a, const ViewFile::Ptr& b) {
		return a->getTimeOpened() < b->getTimeOpened();
	});
	return ret;
}

ViewFile::Ptr ViewFileService::find(const TTHValue& tth) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = files.find(tth);
	return i == files.end() ? nullptr : i->second;
}

ViewFile::Ptr ViewFileService::findByTarget(const std::string& target) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = byTarget.find(keyOf(target));
	if(i == byTarget.end()) {
		return nullptr;
	}
	auto f = files.find(i->second);
	return f == files.end() ? nullptr : f->second;
}

ViewFile::Ptr ViewFileService::addLocalFile(const TTHValue& tth, bool text) {
	if(find(tth)) {
		return nullptr;
	}

	auto sm = ShareManager::getInstance();
	if(!sm) {
		throw Exception("The share is not available");
	}

	auto found = sm->findFiles(tth);
	if(found.empty()) {
		throw Exception("File not found");
	}

	const auto& info = found.front();
	auto file = std::make_shared<ViewFile>(tth, info.name, info.realPath, info.size, text, true);
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!files.emplace(tth, file).second) {
			return nullptr;
		}
	}

	fire(ViewFileServiceListener::Added(), file);
	fire(ViewFileServiceListener::Finished(), file);
	return file;
}

ViewFile::Ptr ViewFileService::addUserFile(const std::string& name, const TTHValue& tth, int64_t size, const HintedUser& user, bool text) {
	if(ShareManager::getInstance() && ShareManager::getInstance()->isTTHShared(tth)) {
		return addLocalFile(tth, text);
	}

	if(!user.user || user.user == ClientManager::getInstance()->getMe()) {
		throw Exception("Files can't be downloaded from yourself");
	}

	if(find(tth)) {
		return nullptr;
	}

	auto qm = QueueManager::getInstance();
	if(!qm) {
		throw Exception("The queue is not available");
	}

	// Only the last part of the name: the file belongs in the temporary folder itself.
	auto baseName = name;
	std::replace(baseName.begin(), baseName.end(), '/', PATH_SEPARATOR);
	baseName = Util::validateFileName(Util::getFileName(baseName));

	// The name carries the hash, so two files with the same name don't meet.
	const auto path = Util::getTempPath() + "dcweb-view-" + tth.toBase32().substr(0, 12) + "-" + baseName;
	File::deleteFile(path);

	auto file = std::make_shared<ViewFile>(tth, name, path, size, text, false);
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!files.emplace(tth, file).second) {
			return nullptr;
		}
		byTarget[keyOf(path)] = tth;
	}

	try {
		// Not a download: the flag keeps it out of the queue the web client shows and out of the clone filter.
		qm->add(path, size, tth, user, QueueItem::FLAG_CLIENT_VIEW);
	} catch(...) {
		{
			std::lock_guard<std::mutex> l(mutex);
			files.erase(tth);
			byTarget.erase(keyOf(path));
		}
		throw;
	}

	if(size == 0) {
		// Nothing to transfer: the core makes the empty file and queues nothing.
		ViewFile::Status status;
		status.state = ViewFile::STATE_DOWNLOADED;
		status.text = "Downloaded";
		status.timeFinished = static_cast<time_t>(GET_TIME());
		file->setStatus(status);
		fire(ViewFileServiceListener::Added(), file);
		fire(ViewFileServiceListener::Finished(), file);
		return file;
	}

	fire(ViewFileServiceListener::Added(), file);
	return file;
}

bool ViewFileService::remove(const TTHValue& tth) {
	ViewFile::Ptr file;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = files.find(tth);
		if(i == files.end()) {
			return false;
		}

		file = i->second;
		files.erase(i);
		byTarget.erase(keyOf(file->getPath()));
	}

	if(!file->isLocal()) {
		// In case it is still in the queue.
		if(auto qm = QueueManager::getInstance()) {
			qm->remove(file->getPath());
		}
		File::deleteFile(file->getPath());
	}

	fire(ViewFileServiceListener::Removed(), file);
	return true;
}

bool ViewFileService::setRead(const TTHValue& tth) {
	auto file = find(tth);
	if(!file) {
		return false;
	}

	if(file->setRead(true)) {
		fire(ViewFileServiceListener::ReadChanged(), file);
	}
	return true;
}

std::string ViewFileService::getContentPath(const TTHValue& tth) const {
	if(auto file = find(tth)) {
		if(file->isContentReady()) {
			return file->getPath();
		}
	}

	if(auto sm = ShareManager::getInstance()) {
		auto found = sm->findFiles(tth);
		if(!found.empty()) {
			return found.front().realPath;
		}
	}
	return std::string();
}

void ViewFileService::change(const ViewFile::Ptr& file, const ViewFile::Status& status, bool finished) {
	if(!file->setStatus(status)) {
		return;
	}

	fire(ViewFileServiceListener::StateChanged(), file);
	if(finished) {
		fire(ViewFileServiceListener::Finished(), file);
	}
}

void ViewFileService::on(QueueManagerListener::Finished, QueueItem* qi, const std::string&, int64_t) noexcept {
	if(!qi->isSet(QueueItem::FLAG_CLIENT_VIEW)) {
		return;
	}

	auto file = findByTarget(qi->getTarget());
	if(!file) {
		return;
	}

	ViewFile::Status status;
	status.state = ViewFile::STATE_DOWNLOADED;
	status.text = "Downloaded";
	status.timeFinished = static_cast<time_t>(GET_TIME());
	change(file, status, true);
}

void ViewFileService::on(QueueManagerListener::Removed, QueueItem* qi) noexcept {
	if(!qi->isSet(QueueItem::FLAG_CLIENT_VIEW)) {
		return;
	}

	auto file = findByTarget(qi->getTarget());
	if(!file || file->getStatus().state == ViewFile::STATE_DOWNLOADED) {
		return;
	}

	ViewFile::Status status;
	status.state = ViewFile::STATE_FAILED;
	status.text = "The download was removed from the queue";
	change(file, status, false);
}

void ViewFileService::on(QueueManagerListener::StatusUpdated, QueueItem* qi) noexcept {
	if(!qi->isSet(QueueItem::FLAG_CLIENT_VIEW)) {
		return;
	}

	auto file = findByTarget(qi->getTarget());
	if(!file || file->getStatus().state == ViewFile::STATE_DOWNLOADED) {
		return;
	}

	ViewFile::Status status;
	if(qi->isFinished()) {
		return;
	}
	if(qi->isRunning()) {
		status.state = ViewFile::STATE_DOWNLOADING;
		status.text = "Downloading";
	} else if(qi->getSources().empty()) {
		status.state = ViewFile::STATE_FAILED;
		status.text = "The user has no source for the file";
	} else {
		status.state = ViewFile::STATE_PENDING;
		status.text = "Download pending";
	}
	change(file, status, false);
}

void ViewFileService::on(QueueManagerListener::SourcesUpdated, QueueItem* qi) noexcept {
	on(QueueManagerListener::StatusUpdated(), qi);
}

}
}
