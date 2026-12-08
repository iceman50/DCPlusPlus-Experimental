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

#ifndef DCPLUSPLUS_DCPP_WEB_QUEUE_API_H
#define DCPLUSPLUS_DCPP_WEB_QUEUE_API_H

#include <dcpp/web/api/AsyncStrand.h>
#include <dcpp/web/api/HookApiModule.h>
#include <dcpp/web/api/ListViewController.h>
#include <dcpp/web/modules/QueueService.h>

#include <memory>

namespace dcpp {
namespace web {

class Timer;

/** The properties of the files in the "queue_file_view". */
class QueueFileUtils {
public:
	static const PropertyList properties;
	static const PropertyItemHandler<QueueFile::Ptr> propertyHandler;

	enum Properties {
		PROP_NAME,
		PROP_TARGET,
		PROP_TYPE,
		PROP_SIZE,
		PROP_STATUS,
		PROP_BYTES_DOWNLOADED,
		PROP_PRIORITY,
		PROP_TIME_ADDED,
		PROP_TIME_FINISHED,
		PROP_SPEED,
		PROP_SECONDS_LEFT,
		PROP_SOURCES,
		PROP_BUNDLE,
		PROP_TTH,
		PROP_LAST
	};

	static json serializeProperty(const QueueFile::Ptr& item, int property);
	static std::string getStringInfo(const QueueFile::Ptr& item, int property);
	static double getNumericInfo(const QueueFile::Ptr& item, int property);
	static int compareItems(const QueueFile::Ptr& a, const QueueFile::Ptr& b, int property);
	static PropertyIdSet changedToProperties(int mask);
};

/** The properties of the bundles in the "queue_bundle_view". */
class QueueBundleUtils {
public:
	static const PropertyList properties;
	static const PropertyItemHandler<QueueBundle::Ptr> propertyHandler;

	enum Properties {
		PROP_NAME,
		PROP_TARGET,
		PROP_TYPE,
		PROP_SIZE,
		PROP_STATUS,
		PROP_BYTES_DOWNLOADED,
		PROP_PRIORITY,
		PROP_TIME_ADDED,
		PROP_TIME_FINISHED,
		PROP_SPEED,
		PROP_SECONDS_LEFT,
		PROP_SOURCES,
		PROP_LAST
	};

	static json serializeProperty(const QueueBundle::Ptr& item, int property);
	static std::string getStringInfo(const QueueBundle::Ptr& item, int property);
	static double getNumericInfo(const QueueBundle::Ptr& item, int property);
	static int compareItems(const QueueBundle::Ptr& a, const QueueBundle::Ptr& b, int property);
	static PropertyIdSet changedToProperties(int mask);
};

/** "queue": the downloads, as bundles (see QueueBundle) and files. */
class QueueApi : public HookApiModule, private QueueServiceListener {
public:
	explicit QueueApi(Session* session);
	~QueueApi() override;

private:
	// Bundles
	int handleGetBundles(ApiRequest& request);
	int handleRemoveCompletedBundles(ApiRequest& request);
	int handleBundlePriorities(ApiRequest& request);
	int handleAddFileBundle(ApiRequest& request);
	int handleAddDirectoryBundle(ApiRequest& request);
	int handleGetBundleFiles(ApiRequest& request);
	int handleGetBundleSources(ApiRequest& request);
	int handleRemoveBundleSource(ApiRequest& request);
	int handleGetBundle(ApiRequest& request);
	int handleRemoveBundle(ApiRequest& request);
	int handleBundlePriority(ApiRequest& request);
	int handleSearchBundleAlternates(ApiRequest& request);
	int handleShareBundle(ApiRequest& request);

	// Files
	int handleGetFilesByTTH(ApiRequest& request);
	int handleGetFile(ApiRequest& request);
	int handleSearchFileAlternates(ApiRequest& request);
	int handleFilePriority(ApiRequest& request);
	int handleRemoveFile(ApiRequest& request);
	int handleGetFileSources(ApiRequest& request);
	int handleRemoveFileSource(ApiRequest& request);
	int handleGetFileSegments(ApiRequest& request);

	// Anything
	int handleRemoveSource(ApiRequest& request);
	int handleFindDupePaths(ApiRequest& request);
	int handleIsPathQueued(ApiRequest& request);

	QueueBundle::Ptr getBundle(ApiRequest& request) const;
	QueueFile::Ptr getFile(ApiRequest& request) const;
	QueueService& getService() const noexcept;

	void on(QueueServiceListener::FileAdded, const QueueFile::Ptr& file) noexcept override;
	void on(QueueServiceListener::FileRemoved, const QueueFile::Ptr& file) noexcept override;
	void on(QueueServiceListener::FileUpdated, const QueueFile::Ptr& file, int mask) noexcept override;
	void on(QueueServiceListener::BundleAdded, const QueueBundle::Ptr& bundle) noexcept override;
	void on(QueueServiceListener::BundleRemoved, const QueueBundle::Ptr& bundle) noexcept override;
	void on(QueueServiceListener::BundleUpdated, const QueueBundle::Ptr& bundle, int mask) noexcept override;

	void sendFileUpdate(const QueueFile::Ptr& file, int mask);
	void sendBundleUpdate(const QueueBundle::Ptr& bundle, int mask);

	AsyncStrand strand;
	ListViewController<QueueBundle::Ptr> bundleView;
	ListViewController<QueueFile::Ptr> fileView;
};

}
}

#endif
