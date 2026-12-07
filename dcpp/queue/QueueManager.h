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

#ifndef DCPLUSPLUS_DCPP_QUEUE_MANAGER_H
#define DCPLUSPLUS_DCPP_QUEUE_MANAGER_H

#include <optional>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <unordered_map>

#include <dcpp/hub/ClientManagerListener.h>
#include <dcpp/core/thread/CriticalSection.h>
#include <dcpp/filelist/DirectoryListing.h>
#include <dcpp/core/classes/Exception.h>
#include <dcpp/core/io/File.h>
#include <dcpp/hash/value/MerkleTree.h>
#include <dcpp/queue/QueueItem.h>
#include <dcpp/queue/QueueManagerListener.h>
#include <dcpp/search/SearchManagerListener.h>
#include <dcpp/core/Singleton.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/user/User.h>

namespace dcpp {

using std::function;
using std::nullopt;
using std::optional;
using std::list;
using std::pair;
using std::unordered_multimap;
using std::unordered_map;

STANDARD_EXCEPTION(QueueException);
EXTEND_EXCEPTION(QueueSelfException, QueueException);

class UserConnection;

class DirectoryItem {
public:
	typedef DirectoryItem* Ptr;
	typedef unordered_multimap<UserPtr, Ptr, User::Hash> DirectoryMap;
	typedef DirectoryMap::iterator DirectoryIter;
	typedef pair<DirectoryIter, DirectoryIter> DirectoryPair;

	typedef vector<Ptr> List;
	typedef List::iterator Iter;

	DirectoryItem() : priority(QueueItem::DEFAULT) { }
	DirectoryItem(const HintedUser& aUser, const string& aName, const string& aTarget,
		QueueItem::Priority p) : name(aName), target(aTarget), priority(p), hintedUser(aUser) { }
	~DirectoryItem() { }

	UserPtr& getUser() { return hintedUser.user; }
	void setUser(const UserPtr& aUser) { hintedUser.user = aUser; }
	const HintedUser& getHintedUser() const { return hintedUser; }

	GETSET(string, name, Name);
	GETSET(string, target, Target);
	GETSET(QueueItem::Priority, priority, Priority);
private:
	HintedUser hintedUser;
};

class ConnectionQueueItem;
class QueueLoader;

class QueueManager : public Singleton<QueueManager>, public Speaker<QueueManagerListener>, private TimerManagerListener,
	private SearchManagerListener, private ClientManagerListener
{
public:
	typedef list<QueueItemPtr> QueueItemList;

	/** Add a file to the queue. */
	void add(const string& aTarget, int64_t aSize, const TTHValue& root, const HintedUser& aUser,
		int aFlags = 0, bool addBad = true);
	/** Queue known magnet metadata without inventing a source user. */
	void addMagnet(const string& target, int64_t size, const TTHValue& root);

	/** Add a user's filelist to the queue. */
	void addList(const HintedUser& HintedUser, int aFlags, const string& aInitialDir = Util::emptyString);
	/** Readd a source that was removed */
	void readd(const string& target, const HintedUser& aUser);
	/** Add a directory to the queue (downloads filelist and matches the directory). */
	void addDirectory(const string& aDir, const HintedUser& aUser, const string& aTarget,
		QueueItem::Priority p = QueueItem::DEFAULT) noexcept;
	/** Whether a directory download of this user and directory is waiting for the file list. */
	bool isDirectoryPending(const UserPtr& aUser, const string& aDir) const noexcept;
	/** Forget a directory download that is waiting for the file list. @return false when there is none */
	bool cancelDirectory(const UserPtr& aUser, const string& aDir) noexcept;
	/** Retry a rejected recursive partial list as a conventional full file list. */
	bool fallbackRecursiveList(const string& target) noexcept;

	int matchListing(const DirectoryListing& dl) noexcept;

	bool getTTH(const string& name, TTHValue& tth) noexcept;

	int64_t getSize(const string& target) noexcept;
	int64_t getPos(const string& target) noexcept;
	void getSizeInfo(int64_t& size, int64_t& pos, const string& target) noexcept;

	/** Move the target location of a queued item. Running items are silently ignored */
	void move(const string& aSource, const string& aTarget) noexcept;

	void remove(const string& aTarget) noexcept;
	/** Remove queued files whose TTH is already shared ("Don't download files already in share"). */
	void removeSharedDownloads() noexcept;
	void removeSource(const string& aTarget, const UserPtr& aUser, int reason, bool removeConn = true) noexcept;
	void removeSource(const UserPtr& aUser, int reason) noexcept;

	void recheck(const string& aTarget);

	void setPriority(const string& aTarget, QueueItem::Priority p) noexcept;
	bool togglePause(const string& target) noexcept;

	StringList getTargets(const TTHValue& tth);

	void lockedOperation(const function<void (const QueueItem::StringMap&)>& currentQueue);

	Download* getDownload(UserConnection& aSource) noexcept;
	void putDownload(Download* aDownload, bool finished) noexcept;

	pair<size_t, int64_t> getQueued(const UserPtr& aUser) const;

	/** @return The highest priority download the user has, PAUSED may also mean no downloads */
	QueueItem::Priority hasDownload(const UserPtr& aUser, MCNDownloadType type = MCNDownloadType::ANY,
		const string* hubUrl = nullptr) noexcept;

	int countOnlineSources(const string& aTarget);

	void loadQueue(function<void (float)> progressF) noexcept;
	void saveQueue(bool force = false) noexcept;

	string getListPath(const HintedUser& user);
	/** Where the queue keeps the request for a folder of a user's list (a partial list), the same one addList(..., FLAG_PARTIAL_LIST, dir) makes. */
	string getPartialListTarget(const HintedUser& user, const string& dir);
	void noDeleteFileList(const string& path);

	bool hasRunning(void) const {
		Lock l(cs);
		return !userQueue.isEmpty();
	};

	GETSET(uint64_t, lastSave, LastSave);
	GETSET(string, queueFile, QueueFile);

private:
	bool changePriority(const string& target, QueueItem::Priority priority, bool toggle) noexcept;
	static const int64_t MOVER_LIMIT = 10*1024*1024;

	template<typename T>
	class PointerQueue {
	public:
		explicit PointerQueue(size_t = 0) noexcept { }

		void push(T* value) {
			std::lock_guard<std::mutex> l(cs);
			items.push(value);
		}

		bool pop(std::unique_ptr<T>& value) {
			std::lock_guard<std::mutex> l(cs);
			if(items.empty()) {
				return false;
			}

			value.reset(items.front());
			items.pop();
			return true;
		}

	private:
		std::queue<T*> items;
		std::mutex cs;
	};

	class FileMover : public Thread {
	public:
		FileMover() : files(8) { }
		virtual ~FileMover() { join(); }

		void moveFile(const string& source, const string& target, const optional<TTHValue>& root);
		virtual int run();

	private:
		static std::atomic_flag active;
		struct FilePair {
			string first;
			string second;
			optional<TTHValue> root;
		};
		PointerQueue<FilePair> files;
	} mover;

	class Rechecker : public Thread {
		struct DummyOutputStream : OutputStream {
			virtual size_t write(const void*, size_t n) { return n; }
			virtual size_t flush() { return 0; }
		};

	public:
		explicit Rechecker(QueueManager* qm_) : qm(qm_), files(8) { }
		virtual ~Rechecker() { join(); }

		void add(const string& file);
		virtual int run();

	private:
		QueueManager* qm;
		static std::atomic_flag active;
		PointerQueue<string> files;
	} rechecker;

	/** All queue items by target */
	class FileQueue {
	public:
		FileQueue() : tthIndexValid(false) { }
		~FileQueue();
		void add(QueueItem* qi);
		QueueItem* add(const string& aTarget, int64_t aSize, int aFlags, QueueItem::Priority p, const string& aTempTarget, time_t aAdded, const TTHValue& root);

		QueueItem* find(const string& target);
		QueueItemList find(const TTHValue& tth);

		QueueItem* findAutoSearch(StringList& recent);
		size_t getSize() { return queue.size(); }
		QueueItem::StringMap& getQueue() { return queue; }
		void move(QueueItem* qi, const string& aTarget);
		void remove(QueueItem* qi);
	private:
		void addTarget(QueueItem* qi);
		void ensureTTHIndex();
		void removeTTH(QueueItem* qi);
		typedef unordered_multimap<TTHValue, QueueItemPtr> TTHIndex;
		QueueItem::StringMap queue;
		TTHIndex tthIndex;
		bool tthIndexValid;
	};

	/** All queue items indexed by user (this is a cache for the FileQueue really...) */
	class UserQueue {
	public:
		void add(QueueItem* qi);
		void add(QueueItem* qi, const UserPtr& aUser);
		QueueItem* getNext(const UserPtr& aUser, QueueItem::Priority minPrio = QueueItem::LOWEST,
			int64_t wantedSize = 0, const string* hubUrl = nullptr,
			MCNDownloadType type = MCNDownloadType::ANY);
		QueueItem* getRunning(const UserPtr& aUser);
		void addDownload(QueueItem* qi, Download* d);
		void removeDownload(QueueItem* qi, Download* d);
		void removeDownload(QueueItem* qi, const UserPtr& d);
		void remove(QueueItem* qi, bool removeRunning = true);
		void remove(QueueItem* qi, const UserPtr& aUser, bool removeRunning = true);
		void setPriority(QueueItem* qi, QueueItem::Priority p);

		unordered_map<UserPtr, QueueItemList, User::Hash>& getList(size_t i) { return userQueue[i]; }
		bool isRunning(const UserPtr& aUser) const {
			return (running.find(aUser) != running.end());
		}
		bool isEmpty(void) const { return running.empty(); }
		pair<size_t, int64_t> getQueued(const UserPtr& aUser) const;
	private:
		/** QueueItems by priority and user (this is where the download order is determined) */
		unordered_map<UserPtr, QueueItemList, User::Hash> userQueue[QueueItem::LAST];
		/** Currently running downloads, a QueueItem is always either here or in the userQueue */
		unordered_multimap<UserPtr, QueueItemPtr, User::Hash> running;
	};

	friend class QueueLoader;
	friend class Singleton<QueueManager>;

	/** Recognizes a new source that is the same person as an existing one (SKIP_CLONE_SOURCES). */
	class CloneProbe;

	QueueManager();
	virtual ~QueueManager();

	mutable CriticalSection cs;

	/** QueueItems by target */
	FileQueue fileQueue;
	/** QueueItems by user */
	UserQueue userQueue;
	/** Directories queued for downloading */
	DirectoryItem::DirectoryMap directories;
	/** Recent searches list, to avoid searching for the same thing too often */
	StringList recent;
	/** The queue needs to be saved */
	bool dirty;
	/** Next search */
	uint64_t nextSearch;
	/** File lists not to delete */
	StringList protectedFileLists;
	/** Sanity check for the target filename */
	static string checkTarget(const string& aTarget, bool checkExsistence);
	/** Add a source to an existing queue item. Throws if the item already has the user, or, when a
	clone probe is given, a source that looks like the same person. */
	bool addSource(QueueItem* qi, const HintedUser& aUser, Flags::MaskType addBad, CloneProbe* clones = nullptr);
	void addFile(const string& target, int64_t size, const TTHValue& root,
		const HintedUser& user, int flags, bool addBad);

	void processList(const string& name, const HintedUser& user, int flags);
	void processPartialList(const string& xml, const HintedUser& user, int flags, const string& requestedPath, bool recursive);
	void queueNextDirectoryList(const HintedUser& user, bool recursive, int extraFlags = 0,
		const string& initialDir = Util::emptyString);

	void load(const SimpleXML& aXml);
	/** @param root The verified content of a finished download, registered as hashed once moved. */
	void moveFile(const string& source, const string& target, const optional<TTHValue>& root = nullopt);
	static void moveFile_(const string& source, const string& target, const optional<TTHValue>& root = nullopt);
	void moveStuckFile(QueueItem* qi);
	void rechecked(QueueItem* qi);

	void setDirty();

	bool checkSfv(QueueItem* qi, Download* d);
	uint32_t calcCrc32(const string& file);

	void logFinishedDownload(QueueItem* qi, Download* d, bool crcChecked);

	// TimerManagerListener
	virtual void on(TimerManagerListener::Second, uint64_t aTick) noexcept;
	virtual void on(TimerManagerListener::Minute, uint64_t aTick) noexcept;

	// SearchManagerListener
	virtual void on(SearchManagerListener::SR, const SearchResultPtr&) noexcept;

	// ClientManagerListener
	virtual void on(ClientManagerListener::UserConnected, const UserPtr& aUser) noexcept;
	virtual void on(ClientManagerListener::UserDisconnected, const UserPtr& aUser) noexcept;
};

} // namespace dcpp

#endif // !defined(QUEUE_MANAGER_H)
