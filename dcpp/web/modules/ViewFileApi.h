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

#ifndef DCPLUSPLUS_DCPP_WEB_VIEW_FILE_API_H
#define DCPLUSPLUS_DCPP_WEB_VIEW_FILE_API_H

#include <dcpp/web/api/AsyncStrand.h>
#include <dcpp/web/api/ApiModule.h>
#include <dcpp/web/modules/ViewFileService.h>

namespace dcpp {
namespace web {

/** "view_files": the files opened for viewing. Their content is served at /view/<tth>. */
class ViewFileApi : public SubscribableApiModule, private ViewFileServiceListener {
public:
	explicit ViewFileApi(Session* session);
	~ViewFileApi() override;

	static json serializeFile(const ViewFile::Ptr& file);

private:
	int handleGetFiles(ApiRequest& request);
	int handleAddFile(ApiRequest& request);
	int handleGetFile(ApiRequest& request);
	int handleAddLocalFile(ApiRequest& request);
	int handleRemoveFile(ApiRequest& request);
	int handleSetRead(ApiRequest& request);

	ViewFileService& getService() const noexcept;
	ViewFile::Ptr getFile(ApiRequest& request) const;

	void on(ViewFileServiceListener::Added, const ViewFile::Ptr& file) noexcept override;
	void on(ViewFileServiceListener::Removed, const ViewFile::Ptr& file) noexcept override;
	void on(ViewFileServiceListener::StateChanged, const ViewFile::Ptr& file) noexcept override;
	void on(ViewFileServiceListener::Finished, const ViewFile::Ptr& file) noexcept override;
	void on(ViewFileServiceListener::ReadChanged, const ViewFile::Ptr& file) noexcept override;

	static json serializeDownloadState(const ViewFile::Ptr& file);

	AsyncStrand strand;
};

}
}

#endif
