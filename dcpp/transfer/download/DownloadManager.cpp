/*
 * Copyright (C) 2001-2025 Jacek Sieka, arnetheduck on gmail point com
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
#include <dcpp/transfer/download/DownloadManager.h>

#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/queue/QueueManager.h>
#include <dcpp/transfer/download/Download.h>
#include <dcpp/transfer/TransferRate.h>
#include <dcpp/core/io/File.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/user/User.h>
#include <dcpp/connection/UserConnection.h>

#include <algorithm>
#include <limits>
#include <cmath>

// some strange mac definition
#ifdef ff
#undef ff
#endif

namespace dcpp {

DownloadManager::DownloadManager() {
	TimerManager::getInstance()->addListener(this);
}

DownloadManager::~DownloadManager() {
	TimerManager::getInstance()->removeListener(this);
	while(true) {
		{
			Lock l(cs);
			if(downloads.empty())
				break;
		}
		Thread::sleep(100);
	}
}

bool DownloadManager::autodropDue(uint64_t aTick) {
	// Timed from the last check rather than from the tick's whole seconds being a multiple of the
	// interval: Second events arrive a few milliseconds late, which made a multiple of the interval
	// get skipped or hit twice when the clock sat near a second boundary. The ticks of two Second
	// events are not exactly a second apart either, so the next check may come up to half a second
	// early; otherwise an interval of one second would be met only by every other event.
	const uint64_t interval = static_cast<uint64_t>(std::max(1, SETTING(AUTODROP_INTERVAL))) * 1000;
	const uint64_t jitter = 500;
	if(aTick + jitter < lastAutodrop + interval) {
		return false;
	}
	lastAutodrop = aTick;
	return true;
}

bool DownloadManager::isSlowSource(uint64_t aTick, uint64_t aStart, uint64_t aLastActivity, uint64_t aBytes) {
	// A start or activity stamped after this event's tick was taken counts as no time at all, not as
	// an enormous age (which read as "no bytes in forever" and dropped a source that had just begun).
	const uint64_t timeElapsed = TimerManager::elapsed(aTick, aStart);
	const uint64_t timeInactive = TimerManager::elapsed(aTick, aLastActivity);
	const bool timeElapsedOk = timeElapsed >= static_cast<uint64_t>(static_cast<uint32_t>(SETTING(AUTODROP_ELAPSED))) * 1000;
	const bool timeInactiveOk = timeInactive <= static_cast<uint64_t>(static_cast<uint32_t>(SETTING(AUTODROP_INACTIVITY))) * 1000;
	// An elapsed time of 0 is possible with a limit of 0 seconds; it has no speed to measure.
	if(!timeElapsedOk || !timeInactiveOk || aBytes == 0 || timeElapsed == 0) {
		return false;
	}
	return aBytes / timeElapsed * 1000 < static_cast<uint32_t>(SETTING(AUTODROP_SPEED));
}

void DownloadManager::on(TimerManagerListener::Second, uint64_t aTick) noexcept {
	typedef vector<pair<string, UserPtr> > TargetList;
	TargetList dropTargets;

	{
		Lock l(cs);

		DownloadList tickList;

		// Tick each ongoing download
		for(auto i: downloads) {
			if(i->getPos() > 0) {
				tickList.push_back(i);
				i->tick();
			}
		}

		if(!tickList.empty())
			fire(DownloadManagerListener::Tick(), tickList);

		// Automatically remove or disconnect slow sources
		if(autodropDue(aTick)) {
			for(auto d: downloads) {
				bool speedTooLow = isSlowSource(aTick, d->getStart(), d->getUserConnection().getLastActivity(), d->getPos());
				bool isUserList = d->getType() == Transfer::TYPE_FULL_LIST;
				bool onlineSourcesOk = isUserList ?
					true : QueueManager::getInstance()->countOnlineSources(d->getPath()) >= SETTING(AUTODROP_MINSOURCES);
				bool filesizeOk = !isUserList && d->getSize() >= ((int64_t)SETTING(AUTODROP_FILESIZE)) * 1024;
				bool dropIt = (isUserList && SETTING(AUTODROP_FILELISTS)) ||
					(filesizeOk && SETTING(AUTODROP_ALL));
				if(speedTooLow && onlineSourcesOk && dropIt) {
					if(SETTING(AUTODROP_DISCONNECT) && isUserList) {
						d->getUserConnection().disconnect();
					} else {
						dropTargets.push_back(make_pair(d->getPath(), d->getUser()));
					}
				}
			}
		}
	}
	for(auto& i: dropTargets) {
		QueueManager::getInstance()->removeSource(i.first, i.second, QueueItem::Source::FLAG_SLOW_SOURCE);
	}
}

bool DownloadManager::checkIdle(const HintedUser& user, bool smallSlot) {
	Lock l(cs);
	bool revived = false;
	for(auto uc: idlers) {
		if(uc->getUser() == user.user &&
			hubHintMatches(user.hint, uc->getHubUrl()))
		{
			if(uc->isMCN() && uc->isMCNSmall() != smallSlot) {
				continue;
			}
			uc->callAsync([this, uc] { revive(uc); });
			revived = true;
			if(smallSlot || !uc->isMCN()) {
				break;
			}
		}
	}
	return revived;
}

void DownloadManager::revive(UserConnection* uc) {
	{
		Lock l(cs);
		auto i = find(idlers.begin(), idlers.end(), uc);
		if(i == idlers.end())
			return;
		idlers.erase(i);
		browsingIdlers.erase(remove(browsingIdlers.begin(), browsingIdlers.end(), uc), browsingIdlers.end());
	}

	checkDownloads(uc);
}

void DownloadManager::beginBrowsing(const UserPtr& user) {
	if(!user) {
		return;
	}
	Lock l(cs);
	++browsing[user];
}

void DownloadManager::endBrowsing(const UserPtr& user) {
	Lock l(cs);
	auto i = browsing.find(user);
	if(i == browsing.end() || --i->second > 0) {
		return;
	}
	browsing.erase(i);

	// They go as they would have when their last list came. Disconnecting under cs is what keeps them alive
	// here: a connection is deleted only after onFailed, which waits for cs.
	for(auto j = browsingIdlers.begin(); j != browsingIdlers.end();) {
		auto uc = *j;
		if(uc->getUser() == user) {
			j = browsingIdlers.erase(j);
			idlers.erase(remove(idlers.begin(), idlers.end(), uc), idlers.end());
			uc->disconnect();
		} else {
			++j;
		}
	}
}

bool DownloadManager::keepForBrowsing(UserConnection* aConn, bool afterPartialList) {
	if(!afterPartialList) {
		Lock l(cs);
		if(browsing.find(aConn->getUser()) == browsing.end()) {
			return false;
		}
	}
	addIdler(aConn, true);
	return true;
}

void DownloadManager::addIdler(UserConnection* aConn, bool forBrowsing) {
	ConnectionManager::getInstance()->onDownloadIdle(*aConn);
	aConn->setFlag(UserConnection::FLAG_IDLE);
	{
		Lock l(cs);
		aConn->setState(UserConnection::STATE_IDLE);
		idlers.push_back(aConn);
		if(forBrowsing) {
			browsingIdlers.push_back(aConn);
		}
	}
	if(aConn->isMCN()) {
		const bool nextSmall = !aConn->isMCNSmall();
		const auto nextType = nextSmall ? MCNDownloadType::SMALL : MCNDownloadType::NORMAL;
		if(QueueManager::getInstance()->hasDownload(aConn->getUser(), nextType) != QueueItem::PAUSED) {
			ConnectionManager::getInstance()->getDownloadConnection(aConn->getHintedUser(), nextSmall);
		}
	}
}

void DownloadManager::addConnection(UserConnectionPtr conn) {
	if(!conn->isSet(UserConnection::FLAG_SUPPORTS_TTHF) || !conn->isSet(UserConnection::FLAG_SUPPORTS_ADCGET)) {
		// Can't download from these...
		conn->getUser()->setFlag(User::OLD_CLIENT);
		QueueManager::getInstance()->removeSource(conn->getUser(), QueueItem::Source::FLAG_NO_TTHF);
		conn->disconnect();
		return;
	}

	conn->addListener(this);
	checkDownloads(conn);
}

bool DownloadManager::startDownload(QueueItem::Priority prio, bool smallSlot) {
	if(smallSlot) {
		return prio != QueueItem::PAUSED;
	}

	size_t downloadCount = getDownloadCount();

	bool full = (SETTING(DOWNLOAD_SLOTS) != 0) && (downloadCount >= (size_t)SETTING(DOWNLOAD_SLOTS));
	full = full || ((SETTING(MAX_DOWNLOAD_SPEED) != 0) && (getRunningAverage() >= TransferRate::fromKiB(SETTING(MAX_DOWNLOAD_SPEED))));

	if(full) {
		bool extraFull = (SETTING(DOWNLOAD_SLOTS) != 0) && (getDownloadCount() >= (size_t)(SETTING(DOWNLOAD_SLOTS)+3));
		if(extraFull) {
			return false;
		}
		return prio == QueueItem::HIGHEST;
	}

	if(downloadCount > 0) {
		return prio != QueueItem::LOWEST;
	}

	return true;
}

void DownloadManager::checkDownloads(UserConnection* aConn, bool afterPartialList) {
	dcassert(aConn->getDownload() == NULL);

	const auto downloadType = aConn->getMCNDownloadType();
	QueueItem::Priority prio = QueueManager::getInstance()->hasDownload(aConn->getUser(), downloadType);
	if(!startDownload(prio, downloadType == MCNDownloadType::SMALL)) {
		if(prio == QueueItem::PAUSED) {
			// Nothing to download (rather than no slot for it). Partial lists come one folder at a time, so a
			// connection that can fetch them stays for the next folder while they are browsed; a regular MCN
			// connection never fetches them. Closed or not, it ran out of work: ConnectionManager doesn't count
			// its close as a failed attempt that would hold back the next request.
			aConn->setFlag(UserConnection::FLAG_IDLE);
			if(downloadType != MCNDownloadType::NORMAL && keepForBrowsing(aConn, afterPartialList)) {
				return;
			}
		}
		removeConnection(aConn);
		return;
	}

	Download* d = QueueManager::getInstance()->getDownload(*aConn);

	if(!d) {
		addIdler(aConn, false);
		return;
	}

	aConn->unsetFlag(UserConnection::FLAG_IDLE);
	aConn->setState(UserConnection::STATE_SND);

	if(aConn->isSet(UserConnection::FLAG_SUPPORTS_XML_BZLIST) && d->getType() == Transfer::TYPE_FULL_LIST) {
		d->setFlag(Download::FLAG_XML_BZ_LIST);
	}

	{
		Lock l(cs);
		downloads.push_back(d);
	}
	fire(DownloadManagerListener::Requesting(), d);

	dcdebug("Requesting " I64_FMT "/" I64_FMT "\n", d->getStartPos(), d->getSize());

	aConn->send(d->getCommand(aConn->isSet(UserConnection::FLAG_SUPPORTS_ZLIB_GET),
		aConn->isSet(UserConnection::FLAG_SUPPORTS_ZSTD_GET)));
}

void DownloadManager::on(AdcCommand::SND, UserConnection* aSource, const AdcCommand& cmd) noexcept {
	if(aSource->getState() != UserConnection::STATE_SND) {
		dcdebug("DM::onFileLength Bad state, ignoring\n");
		return;
	}

	if(cmd.getParameters().size() < 4) {
		failDownload(aSource, _("Response does not match request"));
		return;
	}
	const string& type = cmd.getParam(0);
	int64_t start = Util::toInt64(cmd.getParam(2));
	int64_t bytes = Util::toInt64(cmd.getParam(3));

	if(type != Transfer::names[aSource->getDownload()->getType()] ||
		cmd.getParam(1) != aSource->getDownload()->getRequestedFile()) {
		// Uhh??? We didn't ask for this...
		aSource->disconnect();
		return;
	}

	const bool zs = cmd.hasFlag("ZS", 4);
	if((zs && cmd.hasFlag("ZL", 4)) || (zs && !aSource->getDownload()->requestedZstd())) {
		failDownload(aSource, _("Response does not match request"));
		return;
	}
	startData(aSource, start, bytes, cmd.hasFlag("ZL", 4), zs);
}

void DownloadManager::startData(UserConnection* aSource, int64_t start, int64_t bytes, bool z, bool zstd) {
	Download* d = aSource->getDownload();
	dcassert(d != NULL);

	dcdebug("Preparing " I64_FMT ":" I64_FMT ", " I64_FMT ":" I64_FMT"\n", d->getStartPos(), start, d->getSize(), bytes);
	if(start != d->getStartPos()) {
		failDownload(aSource, _("Response does not match request"));
		return;
	}
	if(d->getType() == Transfer::TYPE_TREE && !Download::isValidTreeSize(d->getTigerTree().getFileSize(), bytes)) {
		// Refuse before anything is buffered, and stop asking this source for the tree.
		const auto path = d->getPath();
		const auto user = aSource->getUser();
		failDownload(aSource, _("Invalid tree size"));
		QueueManager::getInstance()->removeSource(path, user, QueueItem::Source::FLAG_BAD_TREE, false);
		return;
	}
	if(d->getType() == Transfer::TYPE_PARTIAL_LIST) {
		// Partial lists are kept in memory, so refuse one larger than the limit before buffering it.
		const auto limit = static_cast<int64_t>(std::max(1024, SETTING(MAX_RECEIVED_PARTIAL_LIST_BYTES)));
		if(bytes > limit) {
			const auto path = d->getPath();
			const auto user = aSource->getUser();
			const auto recursive = d->isSet(Download::FLAG_RECURSIVE);
			failDownload(aSource, str(F_("Partial file list is larger than the received partial file list limit (%1%)") %
				Util::formatBytes(limit)));
			// A recursive list is fetched as a full list instead, which is saved to disk.
			if(!recursive || !QueueManager::getInstance()->fallbackRecursiveList(path)) {
				QueueManager::getInstance()->removeSource(path, user, QueueItem::Source::FLAG_FILE_NOT_AVAILABLE, false);
			}
			return;
		}
	}
	if(d->getType() == Transfer::TYPE_FULL_LIST) {
		// Settings in MiB; 0 means no limit.
		const auto mib = [](int setting) { return static_cast<int64_t>(setting) * 1024 * 1024; };
		string refusal;
		if(SETTING(MAX_FILELIST_DOWNLOAD_SIZE) > 0 && bytes > mib(SETTING(MAX_FILELIST_DOWNLOAD_SIZE))) {
			refusal = str(F_("File list is larger than the largest file list to download (%1%)") %
				Util::formatBytes(mib(SETTING(MAX_FILELIST_DOWNLOAD_SIZE))));
		} else if(SETTING(MAX_FILELIST_SIZE) > 0 && bytes > mib(SETTING(MAX_FILELIST_SIZE))) {
			// Opening the list enforces this limit on its XML. The announced size is the XML size, or
			// the smaller compressed size for .bz2 lists, so a larger list could never be opened.
			refusal = str(F_("File list is larger than the maximum file list size (%1%)") %
				Util::formatBytes(mib(SETTING(MAX_FILELIST_SIZE))));
		}
		if(!refusal.empty()) {
			const auto path = d->getPath();
			const auto user = aSource->getUser();
			failDownload(aSource, refusal);
			QueueManager::getInstance()->removeSource(path, user, QueueItem::Source::FLAG_FILE_NOT_AVAILABLE, false);
			return;
		}
	}
	if(d->getSize() == -1) {
		if(bytes >= 0) {
			d->setSize(bytes);
		} else {
			failDownload(aSource, _("Invalid size"));
			return;
		}
	} else if(d->getSize() != bytes || d->getStartPos() != start) {
		// This is not what we requested...
		failDownload(aSource, _("Response does not match request"));
		return;
	}

	try {
		d->open(bytes, z, zstd);
	} catch(const FileException& e) {
		failDownload(aSource, str(F_("Could not open target file: %1%") % e.getError()));
		return;
	} catch(const Exception& e) {
		failDownload(aSource, e.getError());
		return;
	}

	d->setStart(GET_TICK());
	d->tick();
	aSource->setState(UserConnection::STATE_RUNNING);
	ConnectionManager::getInstance()->onDownloadStarted(*aSource);

	fire(DownloadManagerListener::Starting(), d);

	if(d->getPos() == d->getSize() && !z && !zstd) {
		try {
			// Already finished? A zero-byte file list could cause this...
			endData(aSource);
		} catch(const Exception& e) {
			failDownload(aSource, e.getError());
		}
	} else {
		aSource->setDataMode();
	}
}

void DownloadManager::on(UserConnectionListener::Data, UserConnection* aSource, const uint8_t* aData, size_t aLen) noexcept {
	Download* d = aSource->getDownload();
	dcassert(d != NULL);

	try {
		d->addPos(d->getOutput()->write(aData, aLen), aLen);
		d->tick();

		if(d->getOutput()->eof()) {
			endData(aSource);
			aSource->setLineMode(0);
		}
	} catch(const Exception& e) {
		failDownload(aSource, e.getError());
	}
}

/** Download finished! */
void DownloadManager::endData(UserConnection* aSource) {
	dcassert(aSource->getState() == UserConnection::STATE_RUNNING);
	Download* d = aSource->getDownload();
	dcassert(d != NULL);

	if(d->getPos() != d->getSize()) throw Exception("Transfer ended before its declared size");
	if(d->getType() == Transfer::TYPE_TREE) {
		d->getOutput()->flush();

		int64_t bl = 1024;
		while(bl * (int64_t)d->getTigerTree().getLeaves().size() < d->getTigerTree().getFileSize())
			bl *= 2;
		d->getTigerTree().setBlockSize(bl);
		d->getTigerTree().calcRoot();

		if(!(d->getTTH() == d->getTigerTree().getRoot())) {
			// This tree is for a different file, remove from queue...
			removeDownload(d);
			fire(DownloadManagerListener::Failed(), d, _("Full tree does not match TTH root"));

			QueueManager::getInstance()->removeSource(d->getPath(), aSource->getUser(), QueueItem::Source::FLAG_BAD_TREE, false);

			QueueManager::getInstance()->putDownload(d, false);

			checkDownloads(aSource);
			return;
		}
		d->setTreeValid(true);
	} else {
		// First, finish writing the file (flushing the buffers and closing the file...)
		try {
			d->getOutput()->flush();
		} catch(const Exception& e) {
			d->resetPos();
			failDownload(aSource, e.getError());
			return;
		}

		if(d->getType() == Transfer::TYPE_FULL_LIST) {
			// Close the writer before reopening the list for its signature check.
			d->close();
			if(!d->hasValidFileListSignature()) {
				File::deleteFile(d->getTempTarget());
				d->resetPos();
				failDownload(aSource, _("Invalid or damaged file list received"));
				return;
			}
			for(const auto& extension: { ".xml", ".xml.bz2", ".xml.zst" }) {
				const auto old = d->getPath() + extension;
				if(old != d->getTempTarget()) {
					File::deleteFile(old);
					File::deleteFile(old + ".dcfl");
				}
			}
		}

		aSource->setSpeed(d->getAverageSpeed());
		aSource->updateChunkSize(d->getTigerTree().getBlockSize(), d->getSize(), GET_TICK() - d->getStart());

		dcdebug("Download finished: %s, size " I64_FMT ", downloaded " I64_FMT "\n", d->getPath().c_str(), d->getSize(), d->getPos());

		if(SETTING(LOG_DOWNLOADS) && (SETTING(LOG_FILELIST_TRANSFERS) || d->getType() == Transfer::TYPE_FILE)) {
			logDownload(aSource, d);
		}
	}

	const bool partialList = d->getType() == Transfer::TYPE_PARTIAL_LIST;
	removeDownload(d);
	fire(DownloadManagerListener::Complete(), d);

	QueueManager::getInstance()->putDownload(d, true);
	checkDownloads(aSource, partialList);
}


int64_t DownloadManager::getRunningAverage() {
	Lock l(cs);
	int64_t avg = 0;
	for(auto d: downloads) {
		avg += d->getAverageSpeed();
	}
	return avg;
}

void DownloadManager::logDownload(UserConnection* aSource, Download* d) {
	ParamMap params;
	d->getParams(*aSource, params);
	LOG(LogManager::DOWNLOAD, params);
}

void DownloadManager::on(UserConnectionListener::MaxedOut, UserConnection* aSource, string param) noexcept {
	noSlots(aSource, param);
}

void DownloadManager::noSlots(UserConnection* aSource, string param) {
	if(aSource->getState() != UserConnection::STATE_SND) {
		dcdebug("DM::noSlots Bad state, disconnecting\n");
		aSource->disconnect();
		return;
	}

	string extra = param.empty() ? Util::emptyString : str(F_(" - Queued: %1%") % param);
	failDownload(aSource, _("No slots available") + extra);
}

void DownloadManager::onFailed(UserConnection* aSource, const string& aError) {
	{
		Lock l(cs);
 		idlers.erase(remove(idlers.begin(), idlers.end(), aSource), idlers.end());
		browsingIdlers.erase(remove(browsingIdlers.begin(), browsingIdlers.end(), aSource), browsingIdlers.end());
	}
	failDownload(aSource, aError);
}

void DownloadManager::failDownload(UserConnection* aSource, const string& reason) {

	Download* d = aSource->getDownload();

	if(d) {
		removeDownload(d);
		fire(DownloadManagerListener::Failed(), d, reason);

		QueueManager::getInstance()->putDownload(d, false);
	}

	removeConnection(aSource);
}

void DownloadManager::removeConnection(UserConnectionPtr aConn) {
	dcassert(aConn->getDownload() == NULL);
	aConn->removeListener(this);
	aConn->disconnect();
}

void DownloadManager::removeDownload(Download* d) {
	if(d->getOutput()) {
		if(d->getActual() > 0) {
			try {
				d->getOutput()->flush();
			} catch(const Exception&) {
			}
		}
	}

	{
		Lock l(cs);
		dcassert(find(downloads.begin(), downloads.end(), d) != downloads.end());

		downloads.erase(remove(downloads.begin(), downloads.end(), d), downloads.end());
	}
}

void DownloadManager::on(UserConnectionListener::FileNotAvailable, UserConnection* aSource) noexcept {
	fileNotAvailable(aSource);
}

/** @todo Handle errors better */
void DownloadManager::on(AdcCommand::STA, UserConnection* aSource, const AdcCommand& cmd) noexcept {
	if(cmd.getParameters().size() < 2) {
		aSource->disconnect();
		return;
	}

	const string& err = cmd.getParameters()[0];
	if(err.length() != 3) {
		aSource->disconnect();
		return;
	}

	switch(Util::toInt(err.substr(0, 1))) {
	case AdcCommand::SEV_FATAL:
		aSource->disconnect();
		return;
	case AdcCommand::SEV_RECOVERABLE:
		switch(Util::toInt(err.substr(1))) {
		case AdcCommand::ERROR_FILE_NOT_AVAILABLE:
			fileNotAvailable(aSource);
			return;
		case AdcCommand::ERROR_SLOTS_FULL:
			string param;
			noSlots(aSource, cmd.getParam("QP", 0, param) ? param : Util::emptyString);
			return;
		}
		break;
	case AdcCommand::SEV_SUCCESS:
		// We don't know any messages that would give us these...
		dcdebug("Unknown success message %s %s", err.c_str(), cmd.getParam(1).c_str());
		return;
	}
	aSource->disconnect();
}

void DownloadManager::fileNotAvailable(UserConnection* aSource) {
	if(aSource->getState() != UserConnection::STATE_SND) {
		dcdebug("DM::fileNotAvailable Invalid state, disconnecting");
		aSource->disconnect();
		return;
	}

	Download* d = aSource->getDownload();
	dcassert(d != NULL);
	dcdebug("File Not Available: %s\n", d->getPath().c_str());

	removeDownload(d);
	const auto recursiveFallback = d->getType() == Transfer::TYPE_PARTIAL_LIST &&
		d->isSet(Download::FLAG_RECURSIVE) && QueueManager::getInstance()->fallbackRecursiveList(d->getPath());
	if(!recursiveFallback) {
		fire(DownloadManagerListener::Failed(), d, str(F_("%1%: File not available") % Util::addBrackets(d->getTargetFileName())));
		QueueManager::getInstance()->removeSource(d->getPath(), aSource->getUser(),
			d->getType() == Transfer::TYPE_TREE ? QueueItem::Source::FLAG_NO_TREE : QueueItem::Source::FLAG_FILE_NOT_AVAILABLE, false);
	}

	QueueManager::getInstance()->putDownload(d, false);

	checkDownloads(aSource);
}

} // namespace dcpp
