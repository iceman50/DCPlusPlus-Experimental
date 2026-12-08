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

#ifndef DCPLUSPLUS_DCPP_WEB_FILELIST_SERVICE_H
#define DCPLUSPLUS_DCPP_WEB_FILELIST_SERVICE_H

#include <dcpp/core/Speaker.h>
#include <dcpp/forward.h>
#include <dcpp/hash/value/MerkleTree.h>
#include <dcpp/queue/QueueItem.h>
#include <dcpp/queue/QueueManagerListener.h>
#include <dcpp/user/HintedUser.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace dcpp {

class DirectoryListing;

namespace web {

class Timer;
class WebServerManager;

/** A file or a folder of a file list, as it was when the folder was read. Nothing here points into the list. */
class FilelistItem {
public:
	typedef std::shared_ptr<FilelistItem> Ptr;

	FilelistItem(uint32_t token, const std::string& name, const std::string& adcPath, bool directory) :
		token(token), name(name), adcPath(adcPath), directory(directory) { }

	uint32_t getToken() const noexcept { return token; }

	const uint32_t token;
	const std::string name;
	/** "/" separated; a folder's ends with "/". */
	const std::string adcPath;
	const bool directory;

	int64_t size = 0;
	time_t date = 0;
	TTHValue tth;
	/** For a folder: whether its content is known (a partial list has folders that are not read yet). */
	bool complete = true;
	/** For a folder: how many files and folders it holds directly (-1 when unknown). */
	int files = -1;
	int directories = -1;
	/** A SearchDupe: what the file is in the share and the queue (folders have none). */
	int dupe = 0;
};

/**
 * One open file list: a user's, or this client's own.
 *
 * A user's list is either whole (downloaded once and read from disk) or partial (a folder at a time is asked
 * from the user and merged into the list in memory, so the first folder shows at once). Users of NMDC hubs
 * only have whole lists.
 */
class FilelistEntry {
public:
	typedef std::shared_ptr<FilelistEntry> Ptr;

	enum State { STATE_PENDING, STATE_DOWNLOADING, STATE_FAILED, STATE_LOADING, STATE_LOADED };

	struct Location {
		/** The folder shown, "/" separated with "/" at the end. */
		std::string path;
		/** The folder as an item (its size is the total of what is in it). */
		FilelistItem::Ptr directory;
	};

	FilelistEntry(const HintedUser& user, bool own, std::function<int (const TTHValue&)> dupeFinder, bool partial = false);
	~FilelistEntry();

	/** The id in the API: the CID of the user. */
	const std::string& getId() const noexcept { return id; }
	bool isOwn() const noexcept { return own; }
	/** Whether the list is asked from the user a folder at a time. */
	bool isPartial() const noexcept { return partial; }
	HintedUser getUser() const;
	void setUser(const HintedUser& user);

	State getState() const;
	std::string getStateText() const;
	time_t getTimeFinished() const;
	/** @return whether it changed */
	bool setState(State state, const std::string& text);

	bool isRead() const;
	bool setRead(bool value);

	/** Where the file list is kept in the queue (set once it is known). */
	std::string getTarget() const;
	void setTarget(const std::string& target);

	/** The folder the client asked to see first. */
	std::string getInitialDirectory() const;
	void setInitialDirectory(const std::string& path);

	bool isLoaded() const { return getState() == STATE_LOADED; }
	/** Whether a folder is shown (a partial list is loading again while it asks for another folder, but has one). */
	bool hasLocation() const;
	std::optional<Location> getLocation() const;
	std::vector<FilelistItem::Ptr> getItems() const;
	FilelistItem::Ptr findItem(uint32_t token) const;
	int64_t getTotalSize() const;

	/**
	 * What the hooks of the clients said about the items of the list, by their paths: whether they are
	 * shown. It belongs to the list, not to a client's view of it, so each item is asked about once however
	 * many clients look at the list. Held while the hooks are asked.
	 */
	std::mutex filterMutex;
	std::map<std::string, bool> filtered;
	int getTotalFiles() const;

	/**
	 * Read the file list from disk (slow: call from a worker). Shows the initial folder when it exists, the
	 * root otherwise.
	 * @throws Exception when the file can't be read
	 */
	void load(const std::string& path);
	/** Show another folder. @return false when the list has no such folder */
	bool changeDirectory(const std::string& adcPath);
	/**
	 * Queue a folder of the list for download.
	 * @param waitsForList set when the folder is not read completely and the client fetches it first
	 * @return false when the list has no such folder
	 * @throws Exception when it can't be queued
	 */
	bool download(const std::string& adcPath, const std::string& target, bool highPriority, bool& waitsForList);

	// ---- Partial lists

	/** What the list knows of a folder. */
	enum DirectoryStatus {
		/** The list has no such folder. */
		DIRECTORY_MISSING,
		/** The folder is there, but what it holds is not known yet (or not all of it). */
		DIRECTORY_INCOMPLETE,
		DIRECTORY_COMPLETE
	};

	struct PartialUpdate {
		/** The folder shown (or its content) changed. */
		bool shown = false;
		/** A folder that is still wanted and has to be asked for. */
		std::string missing;
	};

	/** Show the folder when the list has it (a partial list may know it without its content). */
	DirectoryStatus showDirectory(const std::string& adcPath);
	/**
	 * Merge a partial list the user sent. The folder that is wanted is shown when it is there; the folder that is
	 * shown is shown again when it was part of the new data.
	 * @throws Exception when the data can't be read
	 */
	PartialUpdate mergePartial(const std::string& xml);

	/** A folder the client has asked the user for (path "/" separated, "/" at the end) and where the queue keeps the request. */
	void addRequest(const std::string& adcPath, const std::string& target);
	/** The user answered; @return false when the folder was not asked for. */
	bool finishRequest(const std::string& adcPath);
	/** The queue gave up on a request. @return the folder, empty when the target is not a request of this list */
	std::string finishRequestByTarget(const std::string& target);
	bool hasRequest(const std::string& adcPath) const;
	bool hasRequests() const;
	std::vector<std::string> getRequestTargets() const;

	/** The folder to show as soon as the list has it ("" for none). */
	std::string getWanted() const;
	void setWanted(const std::string& adcPath);

private:
	bool showDirectoryUnsafe(const std::string& adcPath);

	const std::string id;
	const bool own;
	const bool partial;
	const std::function<int (const TTHValue&)> dupeFinder;

	mutable std::mutex mutex;
	HintedUser user;
	State state = STATE_PENDING;
	std::string stateText = "Download pending";
	time_t timeFinished = 0;
	bool read = false;
	std::string target;
	std::string initialDirectory = "/";
	std::optional<Location> location;
	std::vector<FilelistItem::Ptr> items;
	int64_t totalSize = 0;
	int totalFiles = 0;
	/** Partial lists: the folders asked for (lower case path -> queue target), and the folder to show when it arrives. */
	std::map<std::string, std::string> requests;
	std::string wanted;

	/** Held while the list itself is used; the list is not safe to share. */
	mutable std::mutex listMutex;
	std::unique_ptr<DirectoryListing> list;
};

/** A folder of a user's share that is being fetched to the download folder. */
struct FilelistDirectoryDownload {
	typedef std::shared_ptr<FilelistDirectoryDownload> Ptr;

	enum State { STATE_PENDING, STATE_QUEUED, STATE_FAILED };

	uint32_t id = 0;
	HintedUser user;
	/** The folder in the user's list, "/" separated. */
	std::string listPath;
	std::string targetName;
	std::string targetDirectory;
	int priority = 4;
	State state = STATE_PENDING;
	std::string error;
	/** Set once the client has been asked; before that "not waiting for it" doesn't mean done. */
	std::atomic<bool> asked { false };
};

class FilelistServiceListener {
public:
	virtual ~FilelistServiceListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> EntryCreated;
	typedef X<1> EntryClosed;
	/** The fields of the list that changed: "state", "read", "user", "location". */
	typedef X<2> EntryUpdated;
	/** The folder shown changed (or was read): the items are new. */
	typedef X<3> LocationChanged;
	typedef X<4> DirectoryDownloadAdded;
	typedef X<5> DirectoryDownloadRemoved;
	typedef X<6> DirectoryDownloadProcessed;
	typedef X<7> DirectoryDownloadFailed;

	virtual void on(EntryCreated, const FilelistEntry::Ptr&) noexcept { }
	virtual void on(EntryClosed, const FilelistEntry::Ptr&) noexcept { }
	virtual void on(EntryUpdated, const FilelistEntry::Ptr&, const std::set<std::string>&) noexcept { }
	virtual void on(LocationChanged, const FilelistEntry::Ptr&) noexcept { }
	virtual void on(DirectoryDownloadAdded, const FilelistDirectoryDownload::Ptr&) noexcept { }
	virtual void on(DirectoryDownloadRemoved, const FilelistDirectoryDownload::Ptr&) noexcept { }
	virtual void on(DirectoryDownloadProcessed, const FilelistDirectoryDownload::Ptr&) noexcept { }
	virtual void on(DirectoryDownloadFailed, const FilelistDirectoryDownload::Ptr&, const std::string&) noexcept { }
};

/**
 * The file lists the web clients have open. A list is fetched whole through the queue (nothing is shown on
 * the computer's own screen for it) and read from disk; the folders are then read from memory.
 * Changes must happen where the queue is used; see WebServerManager::runOnCore.
 */
class FilelistService : public Speaker<FilelistServiceListener>, private QueueManagerListener {
public:
	explicit FilelistService(WebServerManager* server);
	~FilelistService();

	void start();
	void stop();

	std::vector<FilelistEntry::Ptr> getEntries() const;
	FilelistEntry::Ptr find(const std::string& cid) const;

	/**
	 * Open the file list of a user.
	 * @return null when it is open already
	 * @throws Exception when the list can't be requested
	 */
	FilelistEntry::Ptr open(const HintedUser& user, const std::string& directory);
	/** Open this client's own list. Same results as open. */
	FilelistEntry::Ptr openOwn();
	/** False when no such list is open. */
	bool close(const std::string& cid);
	/** Show a folder; a list that is not read yet shows it when it is. @return false when the loaded list has no such folder */
	bool changeDirectory(const FilelistEntry::Ptr& entry, const std::string& adcPath, bool reload);
	bool setRead(const FilelistEntry::Ptr& entry);
	/** Move the list to another hub of the same user. */
	void changeHub(const FilelistEntry::Ptr& entry, const std::string& hubUrl);

	/** Match a user's list against the queue (the client does it and logs the result). */
	void matchQueue(const HintedUser& user, const std::string& directory);

	std::vector<FilelistDirectoryDownload::Ptr> getDirectoryDownloads() const;
	FilelistDirectoryDownload::Ptr findDirectoryDownload(uint32_t id) const;
	/** @throws Exception when it is queued already */
	FilelistDirectoryDownload::Ptr addDirectoryDownload(const HintedUser& user, const std::string& listPath, const std::string& targetName,
		const std::string& targetDirectory, int priority);
	bool cancelDirectoryDownload(uint32_t id);

private:
	// QueueManagerListener
	void on(QueueManagerListener::BackgroundPartialList, const HintedUser& user, const std::string& xml, const std::string& path) noexcept override;
	void on(QueueManagerListener::Added, QueueItem* qi) noexcept override;
	void on(QueueManagerListener::Finished, QueueItem* qi, const std::string& dir, int64_t speed) noexcept override;
	void on(QueueManagerListener::Removed, QueueItem* qi) noexcept override;
	void on(QueueManagerListener::StatusUpdated, QueueItem* qi) noexcept override;
	void on(QueueManagerListener::SourcesUpdated, QueueItem* qi) noexcept override;

	FilelistEntry::Ptr findForItem(const QueueItem* qi) const;
	void updated(const FilelistEntry::Ptr& entry, const std::set<std::string>& fields);
	void startLoading(const FilelistEntry::Ptr& entry, const std::string& path);
	/** Ask the user for a folder of a partial list (core thread). @throws Exception when it can't be queued */
	void requestDirectory(const FilelistEntry::Ptr& entry, const std::string& adcPath);
	void processPartialList(const FilelistEntry::Ptr& entry, const std::string& xml);
	/** A folder that was asked for will not come. */
	void requestFailed(const FilelistEntry::Ptr& entry, const std::string& error);
	/** A partial list that has a folder shown says it is loading while folders are asked for, loaded otherwise. */
	void updatePartialState(const FilelistEntry::Ptr& entry);
	/** @return whether the state changed (nothing is sent) */
	bool setPartialState(const FilelistEntry::Ptr& entry);
	void tick();
	void removeDirectoryDownload(const FilelistDirectoryDownload::Ptr& download);

	WebServerManager* const server;
	std::atomic<bool> running { false };
	bool listening = false;
	std::shared_ptr<Timer> timer;

	mutable std::mutex mutex;
	std::map<std::string, FilelistEntry::Ptr> entries;
	std::map<uint32_t, FilelistDirectoryDownload::Ptr> downloads;
	std::atomic<uint32_t> nextDownload { 1 };
};

}
}

#endif
