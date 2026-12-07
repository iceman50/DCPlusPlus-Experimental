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
#include <dcpp/web/modules/TransferService.h>

#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/connection/UserConnection.h>
#include <dcpp/transfer/Transfer.h>
#include <dcpp/transfer/download/Download.h>
#include <dcpp/transfer/download/DownloadManager.h>
#include <dcpp/transfer/upload/Upload.h>
#include <dcpp/transfer/upload/UploadManager.h>
#include <dcpp/util/Util.h>

namespace dcpp {
namespace web {

namespace {

template<class T>
int setField(T& field, const T& value, int flag) {
	if(field == value) {
		return 0;
	}
	field = value;
	return flag;
}

TransferItem::Kind kindOf(const Transfer* t) {
	switch(t->getType()) {
	case Transfer::TYPE_FULL_LIST:
	case Transfer::TYPE_PARTIAL_LIST: return TransferItem::KIND_FILELIST;
	case Transfer::TYPE_TREE: return TransferItem::KIND_TREE;
	default: return TransferItem::KIND_FILE;
	}
}

std::string describe(const Transfer* t, bool download, const char* verb) {
	std::string what;
	switch(kindOf(t)) {
	case TransferItem::KIND_FILELIST: what = "file list"; break;
	case TransferItem::KIND_TREE: what = "TTH"; break;
	default:
		what = "(" + Util::formatBytes(t->getStartPos()) + " - " + Util::formatBytes(t->getStartPos() + t->getSize()) + ")";
	}
	(void)download;
	return std::string(verb) + " " + what;
}

}

// ---- TransferItem --------------------------------------------------------------------------------

TransferItem::TransferItem(uint32_t id, const std::string& connectionToken, const Data& data) :
	id(id), connectionToken(connectionToken), data(std::make_shared<const Data>(data))
{
}

TransferItem::DataPtr TransferItem::getData() const {
	std::lock_guard<std::mutex> l(mutex);
	return data;
}

// ---- TransferService -----------------------------------------------------------------------------

TransferService::TransferService() { }

TransferService::~TransferService() {
	stop();
}

void TransferService::start() {
	if(running.exchange(true)) {
		return;
	}

	if(auto cm = ConnectionManager::getInstance()) {
		cm->addListener(this);
		listeningConnections = true;
	}
	if(auto dm = DownloadManager::getInstance()) {
		dm->addListener(this);
		listeningDownloads = true;
	}
	if(auto um = UploadManager::getInstance()) {
		um->addListener(this);
		listeningUploads = true;
	}
}

void TransferService::stop() {
	if(!running.exchange(false)) {
		return;
	}

	if(listeningConnections) {
		if(auto cm = ConnectionManager::getInstance()) cm->removeListener(this);
		listeningConnections = false;
	}
	if(listeningDownloads) {
		if(auto dm = DownloadManager::getInstance()) dm->removeListener(this);
		listeningDownloads = false;
	}
	if(listeningUploads) {
		if(auto um = UploadManager::getInstance()) um->removeListener(this);
		listeningUploads = false;
	}

	std::lock_guard<std::mutex> l(mutex);
	byToken.clear();
}

std::vector<TransferItem::Ptr> TransferService::getItems() const {
	std::vector<TransferItem::Ptr> ret;
	std::lock_guard<std::mutex> l(mutex);
	ret.reserve(byToken.size());
	for(const auto& i: byToken) {
		ret.push_back(i.second);
	}
	std::sort(ret.begin(), ret.end(), [](const TransferItem::Ptr& a, const TransferItem::Ptr& b) { return a->getToken() < b->getToken(); });
	return ret;
}

TransferItem::Ptr TransferService::find(uint32_t id) const {
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& i: byToken) {
		if(i.second->getToken() == id) {
			return i.second;
		}
	}
	return nullptr;
}

TransferItem::Ptr TransferService::findByToken(const std::string& token) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = byToken.find(token);
	return i == byToken.end() ? nullptr : i->second;
}

void TransferService::remove(const std::string& token) {
	TransferItem::Ptr item;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = byToken.find(token);
		if(i == byToken.end()) {
			return;
		}
		item = i->second;
		byToken.erase(i);
	}
	fire(TransferServiceListener::Removed(), item);
}

template<class F>
TransferItem::Ptr TransferService::change(const std::string& token, const HintedUser& user, bool download, bool create, F f, bool* created) {
	TransferItem::Ptr item;
	bool isNew = false;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = byToken.find(token);
		if(i != byToken.end()) {
			item = i->second;
		} else if(create && running) {
			TransferItem::Data d;
			d.download = download;
			d.user = user.user;
			d.hubUrl = user.hint;
			item = std::make_shared<TransferItem>(nextId++, token, d);
			byToken[token] = item;
			isNew = true;
		} else {
			return nullptr;
		}
	}

	int mask = 0;
	{
		std::lock_guard<std::mutex> l(item->mutex);
		auto d = std::make_shared<TransferItem::Data>(*item->data);
		mask = f(*d);
		if(mask || isNew) {
			item->data = std::move(d);
		}
	}

	if(created) {
		*created = isNew;
	}

	if(isNew) {
		fire(TransferServiceListener::Added(), item);
	} else if(mask) {
		fire(TransferServiceListener::Updated(), item, mask);
	}
	return item;
}

// ---- Connections ---------------------------------------------------------------------------------

void TransferService::on(ConnectionManagerListener::Added, ConnectionQueueItem* cqi) noexcept {
	if(cqi->getType() != CONNECTION_TYPE_DOWNLOAD && cqi->getType() != CONNECTION_TYPE_UPLOAD) {
		return;
	}

	change(cqi->getToken(), cqi->getUser(), cqi->getType() == CONNECTION_TYPE_DOWNLOAD, true, [](TransferItem::Data& d) {
		d.state = TransferItem::STATE_WAITING;
		d.status = "Connecting";
		return TransferItem::CHANGED_STATUS;
	});
}

void TransferService::on(ConnectionManagerListener::Removed, ConnectionQueueItem* cqi) noexcept {
	if(cqi->getType() != CONNECTION_TYPE_DOWNLOAD && cqi->getType() != CONNECTION_TYPE_UPLOAD) {
		return;
	}
	remove(cqi->getToken());
}

void TransferService::on(ConnectionManagerListener::Failed, ConnectionQueueItem* cqi, const std::string& reason) noexcept {
	if(cqi->getType() != CONNECTION_TYPE_DOWNLOAD && cqi->getType() != CONNECTION_TYPE_UPLOAD) {
		return;
	}

	auto item = change(cqi->getToken(), cqi->getUser(), cqi->getType() == CONNECTION_TYPE_DOWNLOAD, true, [&](TransferItem::Data& d) {
		int mask = setField(d.state, TransferItem::STATE_FAILED, TransferItem::CHANGED_STATUS);
		mask |= setField(d.status, reason, TransferItem::CHANGED_STATUS);
		return mask;
	});
	if(item) {
		fire(TransferServiceListener::Failed(), item);
	}
}

void TransferService::on(ConnectionManagerListener::StatusChanged, ConnectionQueueItem* cqi) noexcept {
	if(cqi->getType() != CONNECTION_TYPE_DOWNLOAD && cqi->getType() != CONNECTION_TYPE_UPLOAD) {
		return;
	}

	const bool download = cqi->getType() == CONNECTION_TYPE_DOWNLOAD;
	if(download && cqi->getState() == ConnectionQueueItem::ACTIVE && !cqi->getRunning()) {
		// A connection kept ready for the next file has nothing to show.
		remove(cqi->getToken());
		return;
	}

	const bool connecting = cqi->getState() == ConnectionQueueItem::CONNECTING;
	change(cqi->getToken(), cqi->getUser(), download, connecting && download, [&](TransferItem::Data& d) {
		int mask = setField(d.state, TransferItem::STATE_WAITING, TransferItem::CHANGED_STATUS);
		mask |= setField<std::string>(d.status, connecting ? "Connecting" : "Waiting to retry", TransferItem::CHANGED_STATUS);
		return mask;
	});
}

// ---- Transfers -----------------------------------------------------------------------------------

void TransferService::onTransfer(Transfer* t, bool download, Phase phase, const std::string& reason) {
	const auto& uc = t->getUserConnection();

	StringList flagList;
	t->appendFlags(flagList);
	const std::vector<std::string> flags(flagList.begin(), flagList.end());
	const bool trusted = std::find(flags.begin(), flags.end(), "S") != flags.end();
	const auto tls = uc.getTlsInfo();
	const auto ip = uc.getRemoteIp();

	TransferItem::State state = TransferItem::STATE_RUNNING;
	std::string status;
	switch(phase) {
	case PHASE_REQUESTING: status = describe(t, download, "Requesting"); break;
	case PHASE_STARTING: status = describe(t, download, download ? "Downloading" : "Uploading"); break;
	case PHASE_COMPLETE: state = TransferItem::STATE_FINISHED; status = "Idle"; break;
	case PHASE_FAILED: state = TransferItem::STATE_FAILED; status = reason; break;
	}

	const auto path = t->getPath();
	const auto name = Util::getFileName(path);
	const auto kind = kindOf(t);
	const auto size = t->getSize();
	const auto pos = t->getPos();
	const auto started = t->getStart();

	auto item = change(uc.getToken(), t->getHintedUser(), download, true, [&](TransferItem::Data& d) {
		int mask = 0;
		mask |= setField(d.target, path, TransferItem::CHANGED_TARGET);
		mask |= setField(d.name, name, TransferItem::CHANGED_TARGET);
		mask |= setField(d.kind, kind, TransferItem::CHANGED_TYPE);
		mask |= setField<int64_t>(d.size, size, TransferItem::CHANGED_SIZE);
		mask |= setField<int64_t>(d.bytesTransferred, pos, TransferItem::CHANGED_BYTES);
		mask |= setField<uint64_t>(d.timeStarted, started, TransferItem::CHANGED_STARTED);
		mask |= setField(d.state, state, TransferItem::CHANGED_STATUS);
		mask |= setField(d.status, status, TransferItem::CHANGED_STATUS);
		mask |= setField(d.ip, ip, TransferItem::CHANGED_IP);
		mask |= setField(d.flags, flags, TransferItem::CHANGED_FLAGS);
		mask |= setField(d.encryption, tls, TransferItem::CHANGED_ENCRYPTION);
		mask |= setField(d.trusted, trusted, TransferItem::CHANGED_ENCRYPTION);
		if(phase == PHASE_COMPLETE || phase == PHASE_FAILED) {
			mask |= setField<int64_t>(d.speed, 0, TransferItem::CHANGED_SPEED);
			mask |= setField<int64_t>(d.secondsLeft, 0, TransferItem::CHANGED_SECONDS_LEFT);
		}
		return mask;
	});

	if(!item) {
		return;
	}

	switch(phase) {
	case PHASE_STARTING: fire(TransferServiceListener::Starting(), item); break;
	case PHASE_COMPLETE: fire(TransferServiceListener::Completed(), item); break;
	case PHASE_FAILED: fire(TransferServiceListener::Failed(), item); break;
	default: break;
	}
}

void TransferService::onTick(Transfer* t, bool download) {
	const auto pos = t->getPos();
	const auto size = t->getSize();
	const int64_t speed = static_cast<int64_t>(t->getAverageSpeed());
	const auto left = t->getSecondsLeft();

	change(t->getUserConnection().getToken(), t->getHintedUser(), download, false, [&](TransferItem::Data& d) {
		int mask = 0;
		mask |= setField<int64_t>(d.bytesTransferred, pos, TransferItem::CHANGED_BYTES);
		mask |= setField<int64_t>(d.size, size, TransferItem::CHANGED_SIZE);
		mask |= setField<int64_t>(d.speed, speed, TransferItem::CHANGED_SPEED);
		mask |= setField<int64_t>(d.secondsLeft, left, TransferItem::CHANGED_SECONDS_LEFT);
		return mask;
	});
}

void TransferService::on(DownloadManagerListener::Requesting, Download* d) noexcept {
	onTransfer(d, true, PHASE_REQUESTING, std::string());
}

void TransferService::on(DownloadManagerListener::Starting, Download* d) noexcept {
	onTransfer(d, true, PHASE_STARTING, std::string());
}

void TransferService::on(DownloadManagerListener::Tick, const DownloadList& list) noexcept {
	for(auto d: list) {
		onTick(d, true);
	}
}

void TransferService::on(DownloadManagerListener::Complete, Download* d) noexcept {
	onTransfer(d, true, PHASE_COMPLETE, std::string());
}

void TransferService::on(DownloadManagerListener::Failed, Download* d, const std::string& reason) noexcept {
	onTransfer(d, true, PHASE_FAILED, reason);
}

void TransferService::on(UploadManagerListener::Starting, Upload* u) noexcept {
	onTransfer(u, false, PHASE_STARTING, std::string());
}

void TransferService::on(UploadManagerListener::Tick, const UploadList& list) noexcept {
	for(auto u: list) {
		onTick(u, false);
	}
}

void TransferService::on(UploadManagerListener::Complete, Upload* u) noexcept {
	onTransfer(u, false, PHASE_COMPLETE, std::string());
}

void TransferService::on(UploadManagerListener::Failed, Upload* u, const std::string& reason) noexcept {
	onTransfer(u, false, PHASE_FAILED, reason);
}

}
}
