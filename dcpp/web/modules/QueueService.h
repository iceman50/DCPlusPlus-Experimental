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

#ifndef DCPLUSPLUS_DCPP_WEB_QUEUE_SERVICE_H
#define DCPLUSPLUS_DCPP_WEB_QUEUE_SERVICE_H

#include <dcpp/core/Speaker.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/forward.h>
#include <dcpp/hash/value/MerkleTree.h>
#include <dcpp/queue/QueueItem.h>
#include <dcpp/queue/QueueManagerListener.h>
#include <dcpp/user/HintedUser.h>

#include <atomic>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

class QueueBundle;

/** One queued file as the API shows it. The core's queue items change under its lock, so this keeps a copy. */
class QueueFile {
public:
	typedef std::shared_ptr<QueueFile> Ptr;

	/** What a change touched (the bits of a mask). */
	enum Changed {
		CHANGED_TARGET = 1 << 0,
		CHANGED_SIZE = 1 << 1,
		CHANGED_STATUS = 1 << 2,
		CHANGED_PRIORITY = 1 << 3,
		CHANGED_BYTES = 1 << 4,
		CHANGED_SOURCES = 1 << 5,
		CHANGED_BUNDLE = 1 << 6,
		CHANGED_FINISHED = 1 << 7
	};

	struct Data {
		std::string target;
		int64_t size = 0;
		TTHValue tth;
		/** As the API numbers priorities (see QueueService::toApiPriority). */
		int priority = 4;
		time_t added = 0;
		time_t timeFinished = 0;
		int64_t downloaded = 0;
		int64_t speed = 0;
		int64_t secondsLeft = 0;
		bool finished = false;
		bool running = false;
		/** The file finished and left the core's queue; only the API remembers it. */
		bool retained = false;
		std::shared_ptr<const std::vector<HintedUser>> sources = std::make_shared<const std::vector<HintedUser>>();
		uint32_t bundle = 0;
		/** The bundle (for its name and folder). Cleared when the file leaves it, so nothing holds the other. */
		std::shared_ptr<QueueBundle> bundleRef;
	};
	typedef std::shared_ptr<const Data> DataPtr;

	explicit QueueFile(uint32_t id) : id(id), data(std::make_shared<const Data>()) { }

	uint32_t getToken() const noexcept { return id; }
	DataPtr getData() const;

private:
	friend class QueueService;
	void setData(const Data& d);

	const uint32_t id;
	mutable std::mutex mutex;
	DataPtr data;
};

/**
 * Files queued together from one folder, as one bundle. The core has no bundles: files of one folder added
 * within a few seconds of each other (or added by the API as one directory bundle) are grouped here, and a lone
 * file is a bundle of its own. The grouping is made as files arrive and is not kept across restarts.
 */
class QueueBundle {
public:
	typedef std::shared_ptr<QueueBundle> Ptr;

	enum Changed {
		CHANGED_NAME = 1 << 0,
		CHANGED_SIZE = 1 << 1,
		CHANGED_PRIORITY = 1 << 2,
		CHANGED_STATUS = 1 << 3,
		CHANGED_SOURCES = 1 << 4,
		CHANGED_TICK = 1 << 5
	};

	struct Data {
		std::string name;
		/** A folder (with a separator at the end), or the file of a file bundle. */
		std::string target;
		bool isFile = true;
		int64_t size = 0;
		int64_t downloaded = 0;
		int priority = 4;
		time_t added = 0;
		time_t timeFinished = 0;
		int64_t speed = 0;
		int64_t secondsLeft = 0;
		int files = 0;
		int finishedFiles = 0;
		int runningFiles = 0;
		int directories = 0;
		bool completed = false;
		/** Finished, and all its files are in the share. */
		bool shared = false;
		bool paused = false;
		std::shared_ptr<const std::vector<UserPtr>> sources = std::make_shared<const std::vector<UserPtr>>();
	};
	typedef std::shared_ptr<const Data> DataPtr;

	explicit QueueBundle(uint32_t id) : id(id), data(std::make_shared<const Data>()) { }

	uint32_t getToken() const noexcept { return id; }
	DataPtr getData() const;

private:
	friend class QueueService;
	void setData(const Data& d);

	const uint32_t id;
	mutable std::mutex mutex;
	DataPtr data;
};

class QueueServiceListener {
public:
	virtual ~QueueServiceListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> FileAdded;
	typedef X<1> FileRemoved;
	/** With the mask of what changed (QueueFile::Changed). */
	typedef X<2> FileUpdated;
	typedef X<3> BundleAdded;
	typedef X<4> BundleRemoved;
	/** With the mask of what changed (QueueBundle::Changed). */
	typedef X<5> BundleUpdated;

	virtual void on(FileAdded, const QueueFile::Ptr&) noexcept { }
	virtual void on(FileRemoved, const QueueFile::Ptr&) noexcept { }
	virtual void on(FileUpdated, const QueueFile::Ptr&, int) noexcept { }
	virtual void on(BundleAdded, const QueueBundle::Ptr&) noexcept { }
	virtual void on(BundleRemoved, const QueueBundle::Ptr&) noexcept { }
	virtual void on(BundleUpdated, const QueueBundle::Ptr&, int) noexcept { }
};

/**
 * Follows the client's download queue for the web API. Its events come from the queue's own callbacks, which run
 * under the queue's lock, so they must only be queued for later work (see AsyncStrand). The functions that read
 * never call into the queue.
 */
class QueueService : public Speaker<QueueServiceListener>, private QueueManagerListener, private TimerManagerListener {
public:
	QueueService();
	~QueueService();

	void start();
	void stop();

	/** The API's numbers for the priorities (the core's, plus one: the API has a forced pause the core lacks). */
	static int toApiPriority(QueueItem::Priority priority) noexcept;
	/** @param apiPriority -1 for the default */
	static QueueItem::Priority fromApiPriority(int apiPriority) noexcept;

	std::vector<QueueFile::Ptr> getFiles() const;
	std::vector<QueueBundle::Ptr> getBundles() const;
	QueueFile::Ptr findFile(uint32_t id) const;
	QueueFile::Ptr findFile(const std::string& target) const;
	std::vector<QueueFile::Ptr> findFiles(const TTHValue& tth) const;
	QueueBundle::Ptr findBundle(uint32_t id) const;
	QueueBundle::Ptr getBundleOf(const QueueFile::Ptr& file) const;
	std::vector<QueueFile::Ptr> getBundleFiles(const QueueBundle::Ptr& bundle) const;

	/** The next files that arrive under this folder belong to one bundle (a directory bundle made through the API). */
	void addBundleRoot(const std::string& folder);

	/** Forget a finished file that only this service remembers. False when it isn't one. */
	bool forgetRetained(const QueueFile::Ptr& file);

	struct Totals {
		int64_t queuedBytes = 0;
		size_t runningBundles = 0;
	};
	Totals getTotals() const;

private:
	// QueueManagerListener
	void on(QueueManagerListener::Added, QueueItem* qi) noexcept override;
	void on(QueueManagerListener::Finished, QueueItem* qi, const std::string& dir, int64_t speed) noexcept override;
	void on(QueueManagerListener::Removed, QueueItem* qi) noexcept override;
	void on(QueueManagerListener::Moved, QueueItem* qi, const std::string& oldTarget) noexcept override;
	void on(QueueManagerListener::SourcesUpdated, QueueItem* qi) noexcept override;
	void on(QueueManagerListener::StatusUpdated, QueueItem* qi) noexcept override;

	// TimerManagerListener
	void on(TimerManagerListener::Second, uint64_t tick) noexcept override;

	/** What the bundle adds up from its files. */
	struct Aggregate {
		int64_t size = 0;
		int64_t downloaded = 0;
		int64_t speed = 0;
		int files = 0;
		int finished = 0;
		int running = 0;
		int priorityCount[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
		time_t first = 0;
		time_t last = 0;
		time_t lastFinished = 0;
		std::map<UserPtr, int> users;
		std::map<std::string, int> directories;
		bool usersChanged = false;
	};

	struct BundleState {
		QueueBundle::Ptr bundle;
		std::map<uint32_t, QueueFile::Ptr> members;
		/** Lower case, with a separator at the end. */
		std::string root;
		bool explicitRoot = false;
		/** The folder as it was written (with a separator at the end). */
		std::string folder;
		Aggregate aggregate;
	};

	/** What happened under the lock, told to the listeners after it. */
	struct Events {
		enum { FILE_ADDED, FILE_REMOVED, FILE_UPDATED, BUNDLE_ADDED, BUNDLE_REMOVED, BUNDLE_UPDATED };
		struct Item { int kind; QueueFile::Ptr file; QueueBundle::Ptr bundle; int mask; };
		std::vector<Item> items;
	};
	void deliver(Events& events);

	/** Notice the finished bundles whose files have appeared in the share. Takes the mutex itself. */
	void checkShared(Events& events);

	static bool isTracked(const QueueItem* qi) noexcept;
	static void read(QueueFile::Data& data, const QueueItem* qi);

	// All of these need the mutex.
	void addFile(const QueueFile::Ptr& file, Events& events);
	void removeFile(const QueueFile::Ptr& file, Events& events);
	void changeFile(const QueueFile::Ptr& file, QueueFile::Data data, Events& events);
	void attach(const QueueFile::Ptr& file, Events& events);
	void detach(const QueueFile::Ptr& file, Events& events);
	void apply(BundleState& state, const QueueFile::Data* before, const QueueFile::Data* after);
	/** Rebuild the bundle's data from its aggregate; returns what changed. */
	int refresh(BundleState& state, bool first);
	void trim(Events& events);

	std::atomic<bool> running { false };
	/** When the share was last looked at for finished bundles. */
	std::atomic<uint64_t> shareChecked { 0 };
	bool listening = false;
	bool timing = false;

	mutable std::mutex mutex;
	uint32_t nextFile = 1;
	uint32_t nextBundle = 1;
	std::map<uint32_t, QueueFile::Ptr> files;
	std::map<std::string, QueueFile::Ptr> byTarget;
	/** "Is this file queued" is asked for every search result and every file of a list that is shown. */
	std::multimap<TTHValue, QueueFile::Ptr> byTTH;
	std::map<uint32_t, BundleState> bundles;
	std::map<std::string, std::vector<uint32_t>> bundlesByFolder;
	/** By lower case folder: the folder as it was given, and when. */
	std::map<std::string, std::pair<std::string, time_t>> pendingRoots;
	/** Files that finished and were handed the next Removed as a result of it. */
	std::set<uint32_t> justFinished;
	/** Files with a download running, for the progress ticks. */
	std::set<uint32_t> runningFiles;
	/** Finished files only this service remembers, oldest first. */
	std::vector<uint32_t> retained;
	int64_t queuedBytes = 0;
};

}
}

#endif
