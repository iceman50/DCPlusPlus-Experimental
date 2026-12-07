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

#ifndef DCPLUSPLUS_DCPP_WEB_TRANSFER_SERVICE_H
#define DCPLUSPLUS_DCPP_WEB_TRANSFER_SERVICE_H

#include <dcpp/connection/ConnectionManagerListener.h>
#include <dcpp/core/Speaker.h>
#include <dcpp/forward.h>
#include <dcpp/transfer/download/DownloadManagerListener.h>
#include <dcpp/transfer/upload/UploadManagerListener.h>
#include <dcpp/user/HintedUser.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

/** One transfer connection as the API shows it. The core's transfer objects live only while the core calls us about them, so this keeps a copy. */
class TransferItem {
public:
	typedef std::shared_ptr<TransferItem> Ptr;

	enum State {
		STATE_WAITING,
		STATE_RUNNING,
		STATE_FINISHED,
		STATE_FAILED
	};

	/** What a change touched (the bits of a mask). */
	enum Changed {
		CHANGED_TARGET = 1 << 0,
		CHANGED_TYPE = 1 << 1,
		CHANGED_SIZE = 1 << 2,
		CHANGED_STATUS = 1 << 3,
		CHANGED_BYTES = 1 << 4,
		CHANGED_USER = 1 << 5,
		CHANGED_STARTED = 1 << 6,
		CHANGED_SPEED = 1 << 7,
		CHANGED_SECONDS_LEFT = 1 << 8,
		CHANGED_IP = 1 << 9,
		CHANGED_FLAGS = 1 << 10,
		CHANGED_ENCRYPTION = 1 << 11
	};

	enum Kind {
		KIND_NONE,
		KIND_FILE,
		KIND_FILELIST,
		KIND_TREE
	};

	struct Data {
		bool download = true;
		UserPtr user;
		std::string hubUrl;
		std::string target;
		std::string name;
		Kind kind = KIND_NONE;
		int64_t size = 0;
		int64_t bytesTransferred = 0;
		uint64_t timeStarted = 0;
		int64_t speed = 0;
		int64_t secondsLeft = 0;
		State state = STATE_WAITING;
		std::string status;
		std::string ip;
		std::vector<std::string> flags;
		std::string encryption;
		bool trusted = false;
	};
	typedef std::shared_ptr<const Data> DataPtr;

	TransferItem(uint32_t id, const std::string& connectionToken, const Data& data);

	uint32_t getToken() const noexcept { return id; }
	/** The token the core gives the connection. */
	const std::string& getConnectionToken() const noexcept { return connectionToken; }
	DataPtr getData() const;

private:
	friend class TransferService;

	const uint32_t id;
	const std::string connectionToken;
	mutable std::mutex mutex;
	DataPtr data;
};

class TransferServiceListener {
public:
	virtual ~TransferServiceListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> Added;
	/** With the mask of what changed (TransferItem::Changed). */
	typedef X<1> Updated;
	typedef X<2> Removed;
	typedef X<3> Starting;
	typedef X<4> Completed;
	typedef X<5> Failed;

	virtual void on(Added, const TransferItem::Ptr&) noexcept { }
	virtual void on(Updated, const TransferItem::Ptr&, int) noexcept { }
	virtual void on(Removed, const TransferItem::Ptr&) noexcept { }
	virtual void on(Starting, const TransferItem::Ptr&) noexcept { }
	virtual void on(Completed, const TransferItem::Ptr&) noexcept { }
	virtual void on(Failed, const TransferItem::Ptr&) noexcept { }
};

/** Follows the client's up- and downloads the way the transfer list of the main window does. */
class TransferService : public Speaker<TransferServiceListener>,
	private ConnectionManagerListener, private DownloadManagerListener, private UploadManagerListener
{
public:
	TransferService();
	~TransferService();

	void start();
	void stop();

	std::vector<TransferItem::Ptr> getItems() const;
	TransferItem::Ptr find(uint32_t id) const;

private:
	// ConnectionManagerListener
	void on(ConnectionManagerListener::Added, ConnectionQueueItem* cqi) noexcept override;
	void on(ConnectionManagerListener::Removed, ConnectionQueueItem* cqi) noexcept override;
	void on(ConnectionManagerListener::Failed, ConnectionQueueItem* cqi, const std::string& reason) noexcept override;
	void on(ConnectionManagerListener::StatusChanged, ConnectionQueueItem* cqi) noexcept override;

	// DownloadManagerListener
	void on(DownloadManagerListener::Requesting, Download* d) noexcept override;
	void on(DownloadManagerListener::Starting, Download* d) noexcept override;
	void on(DownloadManagerListener::Tick, const DownloadList& list) noexcept override;
	void on(DownloadManagerListener::Complete, Download* d) noexcept override;
	void on(DownloadManagerListener::Failed, Download* d, const std::string& reason) noexcept override;

	// UploadManagerListener
	void on(UploadManagerListener::Starting, Upload* u) noexcept override;
	void on(UploadManagerListener::Tick, const UploadList& list) noexcept override;
	void on(UploadManagerListener::Complete, Upload* u) noexcept override;
	void on(UploadManagerListener::Failed, Upload* u, const std::string& reason) noexcept override;

	enum Phase { PHASE_REQUESTING, PHASE_STARTING, PHASE_COMPLETE, PHASE_FAILED };
	void onTransfer(Transfer* t, bool download, Phase phase, const std::string& reason);
	void onTick(Transfer* t, bool download);

	/** Change the data of the item for the connection (making the item when it isn't there and create is set); tells the listeners. */
	template<class F>
	TransferItem::Ptr change(const std::string& token, const HintedUser& user, bool download, bool create, F f, bool* created = nullptr);

	TransferItem::Ptr findByToken(const std::string& token) const;
	void remove(const std::string& token);

	std::atomic<bool> running { false };
	std::atomic<uint32_t> nextId { 1 };
	bool listeningConnections = false, listeningDownloads = false, listeningUploads = false;

	mutable std::mutex mutex;
	std::map<std::string, TransferItem::Ptr> byToken;
};

}
}

#endif
