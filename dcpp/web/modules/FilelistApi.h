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

#ifndef DCPLUSPLUS_DCPP_WEB_FILELIST_API_H
#define DCPLUSPLUS_DCPP_WEB_FILELIST_API_H

#include <dcpp/web/api/AsyncStrand.h>
#include <dcpp/web/api/EntityModule.h>
#include <dcpp/web/api/HookApiModule.h>
#include <dcpp/web/api/ListViewController.h>
#include <dcpp/web/modules/FilelistService.h>

#include <map>
#include <memory>
#include <mutex>

namespace dcpp {
namespace web {

class FilelistApi;

/** The properties of the files and folders in a "filelist_view". */
class FilelistUtils {
public:
	static const PropertyList properties;
	static const PropertyItemHandler<FilelistItem::Ptr> propertyHandler;

	enum Properties {
		PROP_NAME,
		PROP_TYPE,
		PROP_SIZE,
		PROP_DATE,
		PROP_PATH,
		PROP_TTH,
		PROP_DUPE,
		PROP_COMPLETE,
		PROP_LAST
	};

	static json serializeProperty(const FilelistItem::Ptr& item, int property);
	static std::string getStringInfo(const FilelistItem::Ptr& item, int property);
	static double getNumericInfo(const FilelistItem::Ptr& item, int property);
	static int compareItems(const FilelistItem::Ptr& a, const FilelistItem::Ptr& b, int property);
};

/** One open file list of the "filelists" module: filelists/<cid>/... */
class FilelistSessionApi : public EntityModule {
public:
	typedef std::shared_ptr<FilelistSessionApi> Ptr;

	FilelistSessionApi(FilelistApi* parent, const FilelistEntry::Ptr& entry);
	~FilelistSessionApi() override;

	const FilelistEntry::Ptr& getEntry() const noexcept { return entry; }

	// These run in order with each other, on a worker.
	void onUpdated(const std::set<std::string>& fields);
	void onLocationChanged();

private:
	int handleUpdateList(ApiRequest& request);
	int handleChangeDirectory(ApiRequest& request);
	int handleSetRead(ApiRequest& request);
	int handleGetItems(ApiRequest& request);
	int handleGetItem(ApiRequest& request);

	FilelistService& getService() const noexcept;

	/**
	 * The items of the folder that is shown, without the ones a hook of a client rejected. The hooks are
	 * asked about an item once (what they said is kept), and for no longer than a limit in one call: the
	 * items after that are shown.
	 */
	std::vector<FilelistItem::Ptr> getVisibleItems();

	FilelistApi* const parent;
	const FilelistEntry::Ptr entry;
	ListViewController<FilelistItem::Ptr> directoryView;
};

/** "filelists": the file lists a client has open, and the directory downloads that wait for a list. */
class FilelistApi : public HookApiModule, private FilelistServiceListener {
public:
	explicit FilelistApi(Session* session);
	~FilelistApi() override;

	static json serializeList(const FilelistEntry::Ptr& entry);
	static json serializeState(const FilelistEntry::Ptr& entry);
	static json serializeLocation(const FilelistEntry::Ptr& entry);
	static json serializeDirectoryDownload(const FilelistDirectoryDownload::Ptr& download);

	FilelistSessionApi::Ptr findChild(const std::string& cid) const;
	FilelistService& getService() const noexcept;

private:
	int handleGetLists(ApiRequest& request);
	int handlePostList(ApiRequest& request);
	int handleOwnList(ApiRequest& request);
	int handleGetList(ApiRequest& request);
	int handleDeleteList(ApiRequest& request);
	int handleForward(ApiRequest& request);
	int handleMatchQueue(ApiRequest& request);

	int handleGetDirectoryDownloads(ApiRequest& request);
	int handlePostDirectoryDownload(ApiRequest& request);
	int handleGetDirectoryDownload(ApiRequest& request);
	int handleDeleteDirectoryDownload(ApiRequest& request);

	FilelistSessionApi::Ptr getChild(ApiRequest& request);
	FilelistSessionApi::Ptr addChild(const FilelistEntry::Ptr& entry);
	void removeChild(const std::string& cid);
	void postToChild(const FilelistEntry::Ptr& entry, std::function<void (FilelistSessionApi&)> f);

	void on(FilelistServiceListener::EntryCreated, const FilelistEntry::Ptr& entry) noexcept override;
	void on(FilelistServiceListener::EntryClosed, const FilelistEntry::Ptr& entry) noexcept override;
	void on(FilelistServiceListener::EntryUpdated, const FilelistEntry::Ptr& entry, const std::set<std::string>& fields) noexcept override;
	void on(FilelistServiceListener::LocationChanged, const FilelistEntry::Ptr& entry) noexcept override;
	void on(FilelistServiceListener::DirectoryDownloadAdded, const FilelistDirectoryDownload::Ptr& download) noexcept override;
	void on(FilelistServiceListener::DirectoryDownloadRemoved, const FilelistDirectoryDownload::Ptr& download) noexcept override;
	void on(FilelistServiceListener::DirectoryDownloadProcessed, const FilelistDirectoryDownload::Ptr& download) noexcept override;
	void on(FilelistServiceListener::DirectoryDownloadFailed, const FilelistDirectoryDownload::Ptr& download, const std::string& error) noexcept override;

	AsyncStrand strand;
	mutable std::mutex childMutex;
	std::map<std::string, FilelistSessionApi::Ptr> children;
};

}
}

#endif
