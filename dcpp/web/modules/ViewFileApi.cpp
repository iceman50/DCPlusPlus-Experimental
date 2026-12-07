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

#include "stdinc.h"
#include <dcpp/web/modules/ViewFileApi.h>

#include <dcpp/web/FileServer.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/DownloadUtils.h>
#include <dcpp/web/modules/FileTypeUtils.h>
#include <dcpp/web/modules/UserUtils.h>

namespace dcpp {
namespace web {

using namespace DownloadUtils;

ViewFileApi::ViewFileApi(Session* s) : SubscribableApiModule(s, Access::VIEW_FILES_VIEW), strand(*this) {
	createSubscriptions({
		"view_file_created",
		"view_file_added",
		"view_file_removed",
		"view_file_updated",
		"view_file_finished"
	});

	handler(Access::VIEW_FILES_VIEW, METHOD_GET, { }, &ViewFileApi::handleGetFiles);
	handler(Access::VIEW_FILES_EDIT, METHOD_POST, { }, &ViewFileApi::handleAddFile);
	handler(Access::VIEW_FILES_VIEW, METHOD_GET, { Param::base32("tth_param") }, &ViewFileApi::handleGetFile);
	handler(Access::VIEW_FILES_EDIT, METHOD_POST, { Param::base32("tth_param") }, &ViewFileApi::handleAddLocalFile);
	handler(Access::VIEW_FILES_EDIT, METHOD_DELETE, { Param::base32("tth_param") }, &ViewFileApi::handleRemoveFile);
	handler(Access::VIEW_FILES_VIEW, METHOD_POST, { Param::base32("tth_param"), Param::exact("read") }, &ViewFileApi::handleSetRead);

	getService().addListener(this);
}

ViewFileApi::~ViewFileApi() {
	getService().removeListener(this);
}

ViewFileService& ViewFileApi::getService() const noexcept {
	return session->getServer()->getViewFiles();
}

json ViewFileApi::serializeDownloadState(const ViewFile::Ptr& file) {
	if(file->isLocal()) {
		return nullptr;
	}

	const auto status = file->getStatus();
	return {
		{ "id", ViewFile::stateId(status.state) },
		{ "str", status.text },
		{ "time_finished", status.state == ViewFile::STATE_DOWNLOADED ? status.timeFinished : 0 }
	};
}

json ViewFileApi::serializeFile(const ViewFile::Ptr& file) {
	const auto mime = FileServer::mimeType(file->getName());
	return {
		{ "id", file->getTTH().toBase32() },
		{ "tth", file->getTTH().toBase32() },
		{ "text", file->isText() },
		{ "read", file->isRead() },
		{ "name", file->getName() },
		{ "download_state", serializeDownloadState(file) },
		{ "type", FileTypeUtils::serializeFileType(file->getName()) },
		{ "time_opened", file->getTimeOpened() },
		{ "content_ready", file->isContentReady() },
		{ "mime_type", mime ? mime : "" }
	};
}

ViewFile::Ptr ViewFileApi::getFile(ApiRequest& request) const {
	const auto tth = request.getStringParam("tth_param");
	auto file = getService().find(TTHValue(tth));
	if(!file) {
		throw RequestException(status::not_found, "File " + tth + " was not found");
	}
	return file;
}

int ViewFileApi::handleGetFiles(ApiRequest& request) {
	json list = json::array();
	for(const auto& f: getService().getFiles()) {
		list.push_back(serializeFile(f));
	}
	request.setResponseBody(list);
	return status::ok;
}

int ViewFileApi::handleAddFile(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto tth = readTTH(body);
	const auto name = JsonUtil::getField<std::string>("name", body, false);
	const auto size = JsonUtil::getField<int64_t>("size", body);
	if(size < 0) {
		JsonUtil::throwError("size", JsonException::ERROR_INVALID, "Invalid size");
	}
	const auto source = UserUtils::readUser(body);
	const auto text = JsonUtil::getOptionalFieldDefault<bool>("text", body, false);

	return answerFromCore(request, [this, keep = request.getSession(), tth, name, size, source, text]() -> json {
		ViewFile::Ptr file;
		try {
			file = getService().addUserFile(name, tth, size, HintedUser(source.user, source.hubUrl), text);
		} catch(const Exception& e) {
			throw RequestException(status::bad_request, e.getError());
		}

		if(!file) {
			throw RequestException(status::bad_request, "File with the same TTH is open already");
		}
		return serializeFile(file);
	});
}

int ViewFileApi::handleAddLocalFile(ApiRequest& request) {
	const TTHValue tth(request.getStringParam("tth_param"));
	const auto text = JsonUtil::getOptionalFieldDefault<bool>("text", request.getRequestBody(), false);

	return answerFromCore(request, [this, keep = request.getSession(), tth, text]() -> json {
		ViewFile::Ptr file;
		try {
			file = getService().addLocalFile(tth, text);
		} catch(const Exception& e) {
			throw RequestException(status::bad_request, e.getError());
		}

		if(!file) {
			throw RequestException(status::bad_request, "File with the same TTH is open already");
		}
		return serializeFile(file);
	});
}

int ViewFileApi::handleGetFile(ApiRequest& request) {
	request.setResponseBody(serializeFile(getFile(request)));
	return status::ok;
}

int ViewFileApi::handleRemoveFile(ApiRequest& request) {
	const auto file = getFile(request);
	const auto tth = file->getTTH();
	return answerFromCore(request, [this, keep = request.getSession(), tth]() -> json {
		getService().remove(tth);
		return nullptr;
	});
}

int ViewFileApi::handleSetRead(ApiRequest& request) {
	const auto file = getFile(request);
	getService().setRead(file->getTTH());
	return status::no_content;
}

void ViewFileApi::on(ViewFileServiceListener::Added, const ViewFile::Ptr& file) noexcept {
	strand.post([this, file] {
		maybeSend("view_file_added", [&] { return serializeFile(file); });
		maybeSend("view_file_created", [&] { return serializeFile(file); });
	});
}

void ViewFileApi::on(ViewFileServiceListener::Removed, const ViewFile::Ptr& file) noexcept {
	strand.post([this, file] {
		maybeSend("view_file_removed", [&] { return serializeFile(file); });
	});
}

void ViewFileApi::on(ViewFileServiceListener::StateChanged, const ViewFile::Ptr& file) noexcept {
	strand.post([this, file] {
		maybeSend("view_file_updated", [&] {
			return json({
				{ "id", file->getTTH().toBase32() },
				{ "download_state", serializeDownloadState(file) }
			});
		});
	});
}

void ViewFileApi::on(ViewFileServiceListener::Finished, const ViewFile::Ptr& file) noexcept {
	strand.post([this, file] {
		maybeSend("view_file_updated", [&] { return serializeFile(file); });
		maybeSend("view_file_finished", [&] { return serializeFile(file); });
	});
}

void ViewFileApi::on(ViewFileServiceListener::ReadChanged, const ViewFile::Ptr& file) noexcept {
	strand.post([this, file] {
		maybeSend("view_file_updated", [&] { return serializeFile(file); });
	});
}

}
}
