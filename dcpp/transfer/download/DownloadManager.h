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

#ifndef DCPLUSPLUS_DCPP_DOWNLOAD_MANAGER_H
#define DCPLUSPLUS_DCPP_DOWNLOAD_MANAGER_H

#include <dcpp/forward.h>

#include <dcpp/transfer/download/DownloadManagerListener.h>
#include <dcpp/connection/UserConnectionListener.h>
#include <dcpp/queue/QueueItem.h>
#include <dcpp/user/User.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/core/Singleton.h>
#include <dcpp/hash/value/MerkleTree.h>
#include <dcpp/core/Speaker.h>

namespace dcpp {

/**
 * Singleton. Use its listener interface to update the download list
 * in the user interface.
 */
class DownloadManager : public Speaker<DownloadManagerListener>,
	private UserConnectionListener, private TimerManagerListener,
	public Singleton<DownloadManager>
{
public:

	/** @internal */
	void addConnection(UserConnectionPtr conn);
	bool checkIdle(const HintedUser& user, bool smallSlot = false);

	/** @return Running average download speed in Bytes/s */
	int64_t getRunningAverage();

	/** @return Number of downloads. */
	size_t getDownloadCount() {
		Lock l(cs);
		return downloads.size();
	}

	bool startDownload(QueueItem::Priority prio, bool smallSlot = false);

	/** A partial file list of @a user is being browsed: a connection to the user that can fetch partial lists
	 * and runs out of work stays open (idle) for the next folder, rather than closing at once. Calls nest; end
	 * each with endBrowsing. Thread safe. */
	void beginBrowsing(const UserPtr& user);
	/** Ends a beginBrowsing. After the last one for @a user, the idle connections kept open for browsing close. */
	void endBrowsing(const UserPtr& user);

private:

	CriticalSection cs;
	DownloadList downloads;
	UserConnectionList idlers;

	/** Users whose partial lists are being browsed, with the number of beginBrowsing calls not yet ended. Guarded by cs. */
	unordered_map<UserPtr, int, User::Hash> browsing;
	/** The idlers that would have closed had they not been kept for browsing; endBrowsing closes them. Guarded by cs. */
	UserConnectionList browsingIdlers;

	/** Keeps @a aConn, which has nothing to download, open as an idler if it was fetching a partial list or its
	 * user's list is being browsed. @return Whether it was kept. */
	bool keepForBrowsing(UserConnection* aConn, bool afterPartialList);
	/** Makes @a aConn, which has nothing to download now, wait as an idler until the queue has work for it. */
	void addIdler(UserConnection* aConn, bool forBrowsing);

	/** Tick of the last slow source check, which runs once per AUTODROP_INTERVAL seconds. Guarded by cs. */
	uint64_t lastAutodrop = 0;

	/** Whether the slow source check is due at @a aTick; if so, it counts as run. cs must be held. */
	bool autodropDue(uint64_t aTick);

	/** Whether a download that began at @a aStart and has fetched @a aBytes is slower than the autodrop limit allows. */
	static bool isSlowSource(uint64_t aTick, uint64_t aStart, uint64_t aLastActivity, uint64_t aBytes);

	void removeConnection(UserConnectionPtr aConn);
	void removeDownload(Download* aDown);
	void fileNotAvailable(UserConnection* aSource);
	void noSlots(UserConnection* aSource, string param = Util::emptyString);

	void logDownload(UserConnection* aSource, Download* d);
	int64_t getResumePos(const string& file, const TigerTree& tt, int64_t startPos);

	void failDownload(UserConnection* aSource, const string& reason);

	friend class Singleton<DownloadManager>;

	DownloadManager();
	virtual ~DownloadManager();

	/** Starts the next download on @a aConn, or makes it wait or close when there is none. @a afterPartialList: it
	 * has just fetched a partial list. */
	void checkDownloads(UserConnection* aConn, bool afterPartialList = false);
	void revive(UserConnection* uc);
	void startData(UserConnection* aSource, int64_t start, int64_t newSize, bool z, bool zstd = false);
	void endData(UserConnection* aSource);

	void onFailed(UserConnection* aSource, const string& aError);

	// UserConnectionListener
	virtual void on(Data, UserConnection*, const uint8_t*, size_t) noexcept;
	virtual void on(Failed, UserConnection* aSource, const string& aError) noexcept { onFailed(aSource, aError); }
	virtual void on(ProtocolError, UserConnection* aSource, const string& aError) noexcept { onFailed(aSource, aError); }
	virtual void on(MaxedOut, UserConnection*, string param = Util::emptyString) noexcept;
	virtual	void on(FileNotAvailable, UserConnection*) noexcept;

	virtual void on(AdcCommand::SND, UserConnection*, const AdcCommand&) noexcept;
	virtual void on(AdcCommand::STA, UserConnection*, const AdcCommand&) noexcept;

	// TimerManagerListener
	virtual void on(TimerManagerListener::Second, uint64_t aTick) noexcept;
};

} // namespace dcpp

#endif // !defined(DOWNLOAD_MANAGER_H)
