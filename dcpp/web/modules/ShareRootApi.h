/*
 * Copyright (C) 2011-2024 AirDC++ Project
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

#ifndef DCPLUSPLUS_DCPP_WEB_SHARE_ROOT_API_H
#define DCPLUSPLUS_DCPP_WEB_SHARE_ROOT_API_H

#include <dcpp/core/header/typedefs.h>
#include <dcpp/hash/HashManagerListener.h>
#include <dcpp/share/ShareManagerListener.h>
#include <dcpp/web/api/AsyncStrand.h>
#include <dcpp/web/api/ListViewController.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

class Timer;

/** One shared folder, as the API shows it. */
class ShareRootItem {
public:
	typedef std::shared_ptr<ShareRootItem> Ptr;

	enum State {
		STATE_NORMAL,
		STATE_PENDING,
		STATE_RUNNING
	};

	struct Data {
		std::string virtualName;
		int64_t size = 0;
		int64_t files = 0;
		int64_t directories = 0;
		uint64_t lastRefreshTime = 0;
		State state = STATE_NORMAL;
	};

	explicit ShareRootItem(const std::string& path);

	const std::string& getToken() const noexcept { return id; }
	const std::string& getPath() const noexcept { return path; }

	Data getData() const;
	void setData(const Data& data);

private:
	const std::string id;
	const std::string path;
	mutable std::mutex mutex;
	Data data;
};

/** The properties of the roots in the "share_root_view". */
class ShareRootUtils {
public:
	static const PropertyList properties;
	static const PropertyItemHandler<ShareRootItem::Ptr> propertyHandler;

	enum Properties {
		PROP_PATH,
		PROP_VIRTUAL_NAME,
		PROP_SIZE,
		PROP_PROFILES,
		PROP_INCOMING,
		PROP_LAST_REFRESH_TIME,
		PROP_STATUS,
		PROP_TYPE,
		PROP_LAST
	};

	static json serializeProperty(const ShareRootItem::Ptr& item, int property);
	static std::string getStringInfo(const ShareRootItem::Ptr& item, int property);
	static double getNumericInfo(const ShareRootItem::Ptr& item, int property);
	static int compareItems(const ShareRootItem::Ptr& a, const ShareRootItem::Ptr& b, int property);
	static bool filterItem(const ShareRootItem::Ptr& item, int property, const StringMatch& match, double number);

	static std::string stateId(ShareRootItem::State state);
};

/** "share_roots": the folders that are shared. */
class ShareRootApi : public SubscribableApiModule, private ShareManagerListener, private HashManagerListener {
public:
	explicit ShareRootApi(Session* session);
	~ShareRootApi() override;

	static json serialize(const ShareRootItem::Ptr& item);

private:
	int handleGetRoots(ApiRequest& request);
	int handleGetRoot(ApiRequest& request);
	int handleAddRoot(ApiRequest& request);
	int handleUpdateRoot(ApiRequest& request);
	int handleRemoveRoot(ApiRequest& request);

	ShareRootItem::Ptr getRoot(ApiRequest& request) const;
	ShareRootItem::Ptr findRoot(const std::string& path) const;
	std::vector<ShareRootItem::Ptr> getRoots() const;
	/** Make the item for a root (it is already shared); the flag says it was new. */
	std::pair<ShareRootItem::Ptr, bool> addRootItem(const std::string& path);
	/** Read what the share knows of the root. */
	ShareRootItem::Data readData(const ShareRootItem::Ptr& item, bool refreshed) const;
	/** Re-read the roots; send updates for the ones that changed. */
	void refreshAll(bool refreshed, const std::string& onlyPath = std::string());
	void announceAdded(const ShareRootItem::Ptr& item);
	void onTimer();

	void on(ShareManagerListener::RootAdded, const std::string& path) noexcept override;
	void on(ShareManagerListener::RootRemoved, const std::string& path) noexcept override;
	void on(ShareManagerListener::RootScanned, const std::string& path) noexcept override;
	void on(ShareManagerListener::RefreshStarted, bool full) noexcept override;
	void on(ShareManagerListener::RefreshCompleted) noexcept override;
	void on(HashManagerListener::TTHDone, const std::string& fileName, const TTHValue& root, int64_t size, uint32_t timestamp, uint64_t jobId) noexcept override;

	AsyncStrand strand;
	std::shared_ptr<Timer> timer;
	std::atomic<bool> fullRefresh { false };
	std::atomic<bool> hashed { false };

	mutable std::mutex mutex;
	std::vector<ShareRootItem::Ptr> roots;
	ListViewController<ShareRootItem::Ptr> view;
};

}
}

#endif
