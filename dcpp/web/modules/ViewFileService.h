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

#ifndef DCPLUSPLUS_DCPP_WEB_VIEW_FILE_SERVICE_H
#define DCPLUSPLUS_DCPP_WEB_VIEW_FILE_SERVICE_H

#include <dcpp/core/Speaker.h>
#include <dcpp/forward.h>
#include <dcpp/hash/value/MerkleTree.h>
#include <dcpp/queue/QueueManagerListener.h>
#include <dcpp/user/HintedUser.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

class WebServerManager;

/** A file a web client opened for viewing: one of the share, or one that is downloaded to the temp folder. */
class ViewFile {
public:
	typedef std::shared_ptr<ViewFile> Ptr;

	enum State { STATE_PENDING, STATE_DOWNLOADING, STATE_DOWNLOADED, STATE_FAILED };

	struct Status {
		State state = STATE_PENDING;
		std::string text;
		time_t timeFinished = 0;
	};

	ViewFile(const TTHValue& tth, const std::string& name, const std::string& path, int64_t size, bool text, bool local);

	const TTHValue& getTTH() const noexcept { return tth; }
	const std::string& getName() const noexcept { return name; }
	const std::string& getPath() const noexcept { return path; }
	int64_t getSize() const noexcept { return size; }
	bool isText() const noexcept { return text; }
	bool isLocal() const noexcept { return local; }
	time_t getTimeOpened() const noexcept { return timeOpened; }

	bool isRead() const;
	/** @return whether it changed */
	bool setRead(bool value);

	Status getStatus() const;
	/** @return whether it changed */
	bool setStatus(const Status& status);
	/** Whether the content can be read (a file of the share always can). */
	bool isContentReady() const;

	static const char* stateId(State state) noexcept;

private:
	const TTHValue tth;
	const std::string name;
	const std::string path;
	const int64_t size;
	const bool text;
	const bool local;
	const time_t timeOpened;

	mutable std::mutex mutex;
	bool read = false;
	Status status;
};

class ViewFileServiceListener {
public:
	virtual ~ViewFileServiceListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> Added;
	typedef X<1> Removed;
	/** The download state changed. */
	typedef X<2> StateChanged;
	/** The content arrived (or the file is one of the share). */
	typedef X<3> Finished;
	/** The read flag changed. */
	typedef X<4> ReadChanged;

	virtual void on(Added, const ViewFile::Ptr&) noexcept { }
	virtual void on(Removed, const ViewFile::Ptr&) noexcept { }
	virtual void on(StateChanged, const ViewFile::Ptr&) noexcept { }
	virtual void on(Finished, const ViewFile::Ptr&) noexcept { }
	virtual void on(ReadChanged, const ViewFile::Ptr&) noexcept { }
};

/**
 * The files the web clients have open for viewing. A file of another user is downloaded to the temp
 * folder through the queue (it is not shown as a download) and removed from there when it is closed.
 * Changes must happen where the queue is used; see WebServerManager::runOnCore.
 */
class ViewFileService : public Speaker<ViewFileServiceListener>, private QueueManagerListener {
public:
	explicit ViewFileService(WebServerManager* server);
	~ViewFileService();

	void start();
	/** Forget the files and delete the downloaded ones. */
	void stop();

	std::vector<ViewFile::Ptr> getFiles() const;
	ViewFile::Ptr find(const TTHValue& tth) const;

	/**
	 * Open a file of a user (a file of the share is opened from the share).
	 * @return null when a file with this hash is open already
	 * @throws Exception for a file that can't be opened
	 */
	ViewFile::Ptr addUserFile(const std::string& name, const TTHValue& tth, int64_t size, const HintedUser& user, bool text);
	/** Open a file of the share. Same results as addUserFile. */
	ViewFile::Ptr addLocalFile(const TTHValue& tth, bool text);
	/** False when no such file is open. */
	bool remove(const TTHValue& tth);
	/** False when no such file is open. */
	bool setRead(const TTHValue& tth);

	/** Where the content of a hash can be read from: an open file whose content is ready, or a shared file. Empty for none. */
	std::string getContentPath(const TTHValue& tth) const;

private:
	// QueueManagerListener
	void on(QueueManagerListener::Finished, QueueItem* qi, const std::string& dir, int64_t speed) noexcept override;
	void on(QueueManagerListener::Removed, QueueItem* qi) noexcept override;
	void on(QueueManagerListener::StatusUpdated, QueueItem* qi) noexcept override;
	void on(QueueManagerListener::SourcesUpdated, QueueItem* qi) noexcept override;

	ViewFile::Ptr findByTarget(const std::string& target) const;
	void change(const ViewFile::Ptr& file, const ViewFile::Status& status, bool finished);
	static std::string keyOf(const std::string& path);

	WebServerManager* const server;
	std::atomic<bool> running { false };
	bool listening = false;

	mutable std::mutex mutex;
	std::map<TTHValue, ViewFile::Ptr> files;
	std::map<std::string, TTHValue> byTarget;
};

}
}

#endif
