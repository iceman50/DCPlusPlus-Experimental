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
#include <dcpp/web/modules/ShareApi.h>

#include <dcpp/core/io/File.h>
#include <dcpp/hash/value/MerkleTree.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/message/RichText.h>
#include <dcpp/user/CID.h>
#include <dcpp/search/SearchResult.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/Serializer.h>
#include <dcpp/web/modules/FavoriteDirectoryApi.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/FileTypeUtils.h>
#include <dcpp/web/modules/FilesystemApi.h>
#include <dcpp/web/modules/ShareProfileApi.h>

#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace dcpp {
namespace web {

namespace {

std::string normalizePath(std::string path) {
	std::replace(path.begin(), path.end(), PATH_SEPARATOR == '\\' ? '/' : '\\', PATH_SEPARATOR);
	return path;
}

/** The group of the extension list in a search ("GR" bit), by the name the API gives it. */
int extensionGroup(const std::string& type) {
	if(type == "audio") return 1 << 0;
	if(type == "compressed") return 1 << 1;
	if(type == "document") return 1 << 2;
	if(type == "executable") return 1 << 3;
	if(type == "picture") return 1 << 4;
	if(type == "video") return 1 << 5;
	return 0;
}

bool isTTH(const std::string& s) {
	if(s.size() != 39) {
		return false;
	}
	return std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '2' && c <= '7'); });
}

}

ShareApi::ShareApi(Session* s) : SubscribableApiModule(s, Access::SHARE_VIEW), strand(*this) {
	createSubscriptions({
		"share_refresh_queued",
		"share_refresh_started",
		"share_refresh_completed",

		// There are no exclusions to change, so these stay quiet.
		"share_exclude_added",
		"share_exclude_removed",

		"share_temp_item_added",
		"share_temp_item_removed"
	});

	handler(Access::ANY, METHOD_GET, { Param::exact("grouped_root_paths") }, &ShareApi::handleGetGroupedRootPaths);
	handler(Access::SHARE_VIEW, METHOD_GET, { Param::exact("stats") }, &ShareApi::handleGetStats);
	handler(Access::ANY, METHOD_POST, { Param::exact("find_dupe_paths") }, &ShareApi::handleFindDupePaths);
	handler(Access::SHARE_VIEW, METHOD_POST, { Param::exact("search") }, &ShareApi::handleSearch);
	handler(Access::ANY, METHOD_POST, { Param::exact("validate_path") }, &ShareApi::handleValidatePath);
	handler(Access::ANY, METHOD_POST, { Param::exact("check_path_shared") }, &ShareApi::handleIsPathShared);

	handler(Access::SHARE_VIEW, METHOD_POST, { Param::exact("directories"), Param::exact("by_real"), Param::exact("content"),
		Param::number("start_pos"), Param::number("max_count") }, &ShareApi::handleGetDirectoryContentByReal);
	handler(Access::SHARE_VIEW, METHOD_POST, { Param::exact("directories"), Param::exact("by_real") }, &ShareApi::handleGetDirectoryByReal);
	handler(Access::SHARE_VIEW, METHOD_POST, { Param::exact("files"), Param::exact("by_real") }, &ShareApi::handleGetFileByReal);
	handler(Access::SHARE_VIEW, METHOD_GET, { Param::exact("files"), Param::base32("id_param") }, &ShareApi::handleGetFilesByTTH);

	handler(Access::SHARE_EDIT, METHOD_POST, { Param::exact("refresh") }, &ShareApi::handleRefreshShare);
	handler(Access::SHARE_EDIT, METHOD_DELETE, { Param::exact("refresh") }, &ShareApi::handleAbortRefresh);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::exact("refresh"), Param::exact("paths") }, &ShareApi::handleRefreshPaths);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::exact("refresh"), Param::exact("virtual") }, &ShareApi::handleRefreshVirtualPath);

	handler(Access::SHARE_VIEW, METHOD_GET, { Param::exact("refresh"), Param::exact("tasks") }, &ShareApi::handleGetRefreshTasks);
	handler(Access::SHARE_EDIT, METHOD_DELETE, { Param::exact("refresh"), Param::exact("tasks"), Param::number("id_param") }, &ShareApi::handleAbortRefreshTask);

	// Skip lists (in the share settings) do what exclusions do in the reference client.
	handler(Access::SHARE_VIEW, METHOD_GET, { Param::exact("excludes") }, &ShareApi::handleGetExcludes);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::exact("excludes"), Param::exact("add") }, &ShareApi::handleUnsupported);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::exact("excludes"), Param::exact("remove") }, &ShareApi::handleUnsupported);

	handler(Access::SHARE_VIEW, METHOD_GET, { Param::exact("temp_shares") }, &ShareApi::handleGetTempShares);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::exact("temp_shares") }, &ShareApi::handleAddTempShare);
	handler(Access::SHARE_EDIT, METHOD_DELETE, { Param::exact("temp_shares"), Param::number("id_param") }, &ShareApi::handleRemoveTempShare);

	if(auto sm = ShareManager::getInstance()) {
		for(const auto& t: sm->getTempShares()) {
			auto item = serializeTempShare(t);
			knownTempShares[item["id"].get<uint32_t>()] = item;
		}
		sm->addListener(this);
	}
}

ShareApi::~ShareApi() {
	if(auto sm = ShareManager::getInstance()) {
		sm->removeListener(this);
	}
}

json ShareApi::serializeItem(const ShareManager::ShareItemInfo& item) {
	return {
		{ "id", FavoriteDirectoryApi::makeId(item.realPath) },
		{ "name", item.name },
		{ "path", item.realPath },
		{ "virtual_path", item.virtualPath },
		{ "size", item.size },
		{ "tth", item.tth ? item.tth->toBase32() : std::string() },
		{ "time", static_cast<int64_t>(item.lastWrite) },
		{ "type", item.directory ? FileTypeUtils::serializeFolderType(item.files, item.directories) : FileTypeUtils::serializeFileType(item.name) },
		{ "profiles", json::array({ ShareProfileApi::DEFAULT_PROFILE }) }
	};
}

json ShareApi::serializeTempShare(const ShareManager::TempShareInfo& item) {
	const auto slash = item.realPath.find_last_of("/\\");
	const auto name = slash == std::string::npos ? item.realPath : item.realPath.substr(slash + 1);
	const auto key = item.realPath + "|" + item.tth.toBase32() + "|" + item.hubKey + "|" + item.recipient.toBase32();
	return {
		{ "id", static_cast<uint32_t>(std::hash<std::string>()(key)) },
		{ "name", name },
		{ "path", item.realPath },
		{ "size", item.size },
		{ "tth", item.tth.toBase32() },
		{ "time_added", item.timestamp },
		{ "type", FileTypeUtils::serializeFileType(name) },
		{ "user", json() }
	};
}

json ShareApi::serializeTask(uint32_t id, bool full, bool running, bool canceled) {
	json paths = json::array();
	if(auto sm = ShareManager::getInstance()) {
		for(const auto& d: sm->getDirectories()) {
			paths.push_back(d.second);
		}
	}

	return {
		{ "id", id },
		{ "real_paths", paths },
		{ "type", full ? "refresh_all" : "refresh_directories" },
		{ "canceled", canceled },
		{ "running", running },
		{ "priority_type", "normal" }
	};
}

int ShareApi::handleGetGroupedRootPaths(ApiRequest& request) {
	std::map<std::string, std::vector<std::string>> grouped;
	if(auto sm = ShareManager::getInstance()) {
		for(const auto& d: sm->getDirectories()) {
			grouped[d.first].push_back(d.second);
		}
	}

	auto list = json::array();
	for(const auto& g: grouped) {
		list.push_back({ { "name", g.first }, { "paths", g.second } });
	}
	request.setResponseBody(list);
	return status::ok;
}

int ShareApi::handleGetStats(ApiRequest& request) {
	auto sm = ShareManager::getInstance();
	if(!sm) {
		return status::no_content;
	}

	const auto stats = sm->getShareStats();
	request.setResponseBody({
		{ "total_file_count", stats.files },
		{ "total_directory_count", stats.directories },
		{ "total_size", stats.size },
		{ "unique_file_count", stats.uniqueFiles },
		{ "average_file_age", stats.averageFileAge },
		{ "profile_count", 1 },
		{ "root_count", stats.roots },

		// This client doesn't keep statistics of the searches it answers.
		{ "total_searches", sm->getHits() },
		{ "total_searches_per_second", 0 },
		{ "auto_searches", 0 },
		{ "tth_searches", 0 },
		{ "unfiltered_recursive_searches_per_second", 0 },
		{ "filtered_searches", 0 },
		{ "recursive_searches", 0 },
		{ "recursive_searches_responded", 0 },
		{ "average_match_ms", 0 },
		{ "average_search_token_count", 0 },
		{ "average_search_token_length", 0 }
	});
	return status::ok;
}

int ShareApi::handleFindDupePaths(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	auto sm = ShareManager::getInstance();
	auto ret = json::array();
	if(!sm) {
		request.setResponseBody(ret);
		return status::ok;
	}

	auto path = JsonUtil::getOptionalField<std::string>("path", body);
	if(path) {
		// Partial paths are fine: only the last name counts.
		for(const auto& p: sm->getDirectoryDupePaths(*path)) {
			ret.push_back(p);
		}
	} else {
		const auto tth = JsonUtil::getField<std::string>("tth", body, false);
		if(!isTTH(tth)) {
			JsonUtil::throwError("tth", JsonException::ERROR_INVALID, "Invalid TTH");
		}

		for(const auto& f: sm->findFiles(TTHValue(tth))) {
			ret.push_back(f.realPath);
		}
	}

	request.setResponseBody(ret);
	return status::ok;
}

int ShareApi::handleSearch(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	auto sm = ShareManager::getInstance();
	if(!sm) {
		request.setResponseBody(json::array());
		return status::ok;
	}

	const auto& query = JsonUtil::rawField("query", body, true);
	const auto pattern = JsonUtil::getOptionalFieldDefault<std::string>("pattern", query, std::string());
	const auto fileType = JsonUtil::getOptionalFieldDefault<std::string>("file_type", query, "any");
	const auto extensions = JsonUtil::getOptionalFieldDefault<std::vector<std::string>>("extensions", query, std::vector<std::string>());
	const auto excluded = JsonUtil::getOptionalFieldDefault<std::vector<std::string>>("excluded", query, std::vector<std::string>());
	const auto minSize = JsonUtil::getOptionalField<int64_t>("min_size", query);
	const auto maxSize = JsonUtil::getOptionalField<int64_t>("max_size", query);
	if(pattern.empty() && extensions.empty()) {
		throw RequestException(status::bad_request, "A valid pattern or file extensions must be provided");
	}

	std::string basePath = "/";
	size_t maxResults = 5;
	if(auto o = body.find("options"); o != body.end() && o->is_object()) {
		basePath = JsonUtil::getOptionalFieldDefault<std::string>("path", *o, "/");
		maxResults = static_cast<size_t>((std::max)(1, JsonUtil::getOptionalFieldDefault<int>("max_results", *o, 5)));
	}

	StringList params;
	if(isTTH(pattern)) {
		params.push_back("TR" + pattern);
	} else {
		// Every word has to be in the name or path.
		std::string word;
		for(auto c: pattern + " ") {
			if(c == ' ') {
				if(!word.empty()) {
					params.push_back("AN" + word);
					word.clear();
				}
			} else {
				word += c;
			}
		}

		for(const auto& e: excluded) {
			params.push_back("NO" + e);
		}
		for(const auto& e: extensions) {
			params.push_back("EX" + e);
		}
		if(const auto group = extensionGroup(fileType)) {
			params.push_back("GR" + std::to_string(group));
		}
		if(fileType == "directory") {
			params.push_back("TY2");
		}
		if(minSize) {
			params.push_back("GE" + std::to_string(*minSize));
		}
		if(maxSize) {
			params.push_back("LE" + std::to_string(*maxSize));
		}
	}

	// Searching the share takes its time; do it where the request can wait.
	auto complete = request.defer();
	addAsyncTask([sm, params, maxResults, basePath, complete] {
		auto ret = json::array();
		try {
			for(const auto& r: sm->search(params, maxResults)) {
				const auto virtualPath = r->getFile();
				if(basePath.size() > 1 && Util::strnicmp(virtualPath, basePath, basePath.size()) != 0) {
					continue;
				}

				const bool directory = r->getType() == SearchResult::TYPE_DIRECTORY;
				StringList realPaths;
				try {
					realPaths = sm->getRealPaths(virtualPath);
				} catch(const ShareException&) { }

				ret.push_back({
					{ "id", FavoriteDirectoryApi::makeId(virtualPath) },
					{ "name", r->getFileName() },
					{ "virtual_path", virtualPath },
					{ "real_paths", realPaths },
					{ "time", 0 },
					{ "type", directory ? FileTypeUtils::serializeFolderType() : FileTypeUtils::serializeFileType(virtualPath) },
					{ "size", r->getSize() },
					{ "tth", directory ? std::string() : r->getTTH().toBase32() }
				});
			}
		} catch(const std::exception& e) {
			complete(status::internal_server_error, json(), ApiRequest::toResponseErrorStr(e.what()));
			return;
		}

		complete(status::ok, ret, json());
	});
	return status::deferred;
}

int ShareApi::handleValidatePath(ApiRequest& request) {
	const auto path = normalizePath(JsonUtil::getField<std::string>("path", request.getRequestBody()));
	auto sm = ShareManager::getInstance();
	if(FilesystemApi::isNetworkPath(path) && !request.getSession()->getUser()->hasPermission(Access::FILESYSTEM_VIEW)) {
		throw RequestException(status::forbidden, "The permission filesystem_view is required for network paths");
	}
	if(!File::isDirectory(path) && File::getSize(path) < 0) {
		throw RequestException(status::not_found, "Path " + path + " doesn't exist");
	}

	if(!sm || !sm->isRealPathShared(path)) {
		throw RequestException(status::expectation_failed, "The path isn't inside a shared directory");
	}

	return status::no_content;
}

int ShareApi::handleIsPathShared(ApiRequest& request) {
	const auto path = normalizePath(JsonUtil::getField<std::string>("path", request.getRequestBody()));
	auto sm = ShareManager::getInstance();
	request.setResponseBody({ { "is_shared", sm && sm->isRealPathShared(path) } });
	return status::ok;
}

int ShareApi::handleGetDirectoryContentByReal(ApiRequest& request) {
	const auto path = normalizePath(JsonUtil::getField<std::string>("path", request.getRequestBody(), false));
	const auto start = request.getRangeParam("start_pos");
	const auto count = request.getRangeParam("max_count");
	auto sm = ShareManager::getInstance();
	auto items = sm ? sm->getDirectoryContent(path) : std::nullopt;
	if(!items) {
		JsonUtil::throwError("path", JsonException::ERROR_INVALID, "Path was not found");
	}

	request.setResponseBody(Serializer::serializeFromPosition(start, count, *items, &ShareApi::serializeItem));
	return status::ok;
}

int ShareApi::handleGetDirectoryByReal(ApiRequest& request) {
	const auto path = normalizePath(JsonUtil::getField<std::string>("path", request.getRequestBody(), false));
	auto sm = ShareManager::getInstance();
	auto item = sm ? sm->getItemByRealPath(path, true) : std::nullopt;
	if(!item) {
		JsonUtil::throwError("path", JsonException::ERROR_INVALID, "Path was not found");
	}

	request.setResponseBody(serializeItem(*item));
	return status::ok;
}

int ShareApi::handleGetFileByReal(ApiRequest& request) {
	const auto path = normalizePath(JsonUtil::getField<std::string>("path", request.getRequestBody(), false));
	auto sm = ShareManager::getInstance();
	auto item = sm ? sm->getItemByRealPath(path, false) : std::nullopt;
	if(!item) {
		JsonUtil::throwError("path", JsonException::ERROR_INVALID, "Path was not found");
	}

	request.setResponseBody(serializeItem(*item));
	return status::ok;
}

int ShareApi::handleGetFilesByTTH(ApiRequest& request) {
	auto sm = ShareManager::getInstance();
	auto list = json::array();
	if(sm) {
		for(const auto& f: sm->findFiles(TTHValue(request.getStringParam("id_param")))) {
			list.push_back(serializeItem(f));
		}
	}

	request.setResponseBody(list);
	return status::ok;
}

json ShareApi::refreshReply(const std::string& result) const {
	if(result != "started") {
		return { { "task", json() }, { "result", result } };
	}
	return { { "task", { { "id", lastTask.load() + 1 } } }, { "result", result } };
}

int ShareApi::handleRefreshShare(ApiRequest& request) {
	// This client has no incoming-only refresh and one kind of priority; the request is still checked.
	JsonUtil::getOptionalFieldDefault<bool>("incoming", request.getRequestBody(), false);
	JsonUtil::getEnumFieldDefault("priority_type", request.getRequestBody(), "normal", { "normal", "manual", "scheduled" });

	return answerFromCore(request, [this, keep = request.getSession()]() -> json {
		auto sm = ShareManager::getInstance();
		if(!sm) {
			throw RequestException(status::service_unavailable, "The share isn't available");
		}

		const bool busy = sm->isRefreshing();
		const bool waiting = busy && sm->isFullRefreshQueued();
		sm->refresh(true, true, false);
		if(waiting) {
			return refreshReply("exists");
		}
		if(busy) {
			strand.post([this] {
				maybeSend("share_refresh_queued", [&] {
					return json({ { "task", serializeTask(lastTask.load() + 1, true, false) } });
				});
			});
		}
		return refreshReply(busy ? "queued" : "started");
	});
}

namespace {

/** Queue a scan of the roots that hold the paths; returns the result to answer with.
 * @throws RequestException (417) when none is shared */
std::string refreshPaths(const StringList& paths) {
	auto sm = ShareManager::getInstance();
	if(!sm) {
		throw RequestException(status::service_unavailable, "The share isn't available");
	}

	const bool busy = sm->isRefreshing();
	try {
		// None queued: the folders are waiting for their scan already.
		if(!sm->refreshRoots(paths)) {
			return "exists";
		}
	} catch(const ShareException& e) {
		throw RequestException(status::expectation_failed, e.getError());
	}
	return busy ? "queued" : "started";
}

}

int ShareApi::handleRefreshPaths(ApiRequest& request) {
	auto raw = JsonUtil::getField<std::vector<std::string>>("paths", request.getRequestBody(), false);
	StringList paths;
	for(const auto& p: raw) {
		if(p.empty()) {
			JsonUtil::throwError("paths", JsonException::ERROR_INVALID, "Path can't be empty");
		}
		paths.push_back(normalizePath(p));
	}

	return answerFromCore(request, [this, keep = request.getSession(), paths]() -> json {
		return refreshReply(refreshPaths(paths));
	});
}

int ShareApi::handleRefreshVirtualPath(ApiRequest& request) {
	const auto path = JsonUtil::getField<std::string>("path", request.getRequestBody(), false);
	return answerFromCore(request, [this, keep = request.getSession(), path]() -> json {
		auto sm = ShareManager::getInstance();
		if(!sm) {
			throw RequestException(status::service_unavailable, "The share isn't available");
		}

		StringList paths;
		try {
			paths = sm->getRealPaths(path);
		} catch(const ShareException& e) {
			throw RequestException(status::bad_request, e.getError());
		}

		return refreshReply(refreshPaths(paths));
	});
}

int ShareApi::handleGetRefreshTasks(ApiRequest& request) {
	auto list = json::array();
	if(auto sm = ShareManager::getInstance(); sm && sm->isRefreshing()) {
		list.push_back(serializeTask(lastTask.load(), lastFull.load(), true));
	}

	request.setResponseBody(list);
	return status::ok;
}

int ShareApi::handleAbortRefresh(ApiRequest& request) {
	return answerFromCore(request, [keep = request.getSession()]() -> json {
		if(auto sm = ShareManager::getInstance()) {
			sm->abortRefresh();
		}
		return nullptr;
	});
}

int ShareApi::handleAbortRefreshTask(ApiRequest& request) {
	// One refresh runs at a time (the others wait as one request), so it is the only task that can stop.
	const auto id = request.getTokenParam();
	auto sm = ShareManager::getInstance();
	if(sm && sm->isRefreshing() && id == lastTask.load()) {
		sm->abortRefresh();
		return status::no_content;
	}

	request.setResponseErrorStr("Refresh task " + request.getStringParam("id_param") + " was not found");
	return status::bad_request;
}

int ShareApi::handleGetExcludes(ApiRequest& request) {
	request.setResponseBody(json::array());
	return status::ok;
}

int ShareApi::handleGetTempShares(ApiRequest& request) {
	auto list = json::array();
	if(auto sm = ShareManager::getInstance()) {
		for(const auto& t: sm->getTempShares()) {
			// Protocol documents are for the protocol, not for people to manage.
			if(!t.exactOnly) {
				list.push_back(serializeTempShare(t));
			}
		}
	}

	request.setResponseBody(list);
	return status::ok;
}

int ShareApi::handleAddTempShare(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto fileId = JsonUtil::getField<std::string>("file_id", body, false);
	auto name = Util::validateFileName(JsonUtil::getField<std::string>("name", body, false));
	if(name.empty()) {
		JsonUtil::throwError("name", JsonException::ERROR_INVALID, "The name can't be empty");
	}

	// The user the file is for, and the hub it is shared on: in the body or in a user object (both are known to clients).
	std::string cid, hubUrl;
	if(body.contains("user") && body["user"].is_object()) {
		cid = JsonUtil::getOptionalFieldDefault<std::string>("cid", body["user"], std::string());
		hubUrl = JsonUtil::getOptionalFieldDefault<std::string>("hub_url", body["user"], std::string());
	}
	if(body.contains("cid") && body["cid"].is_string()) {
		cid = body["cid"].get<std::string>();
	}
	if(body.contains("hub_url") && body["hub_url"].is_string()) {
		hubUrl = body["hub_url"].get<std::string>();
	}

	CID recipient;
	if(!cid.empty()) {
		if(!ApiModule::Param::base32("cid").matches(cid)) {
			JsonUtil::throwError("cid", JsonException::ERROR_INVALID, "Invalid CID");
		}
		recipient = CID(cid);
		if(hubUrl.empty()) {
			// The user's hub, when the user is on one only.
			const auto hubs = ClientManager::getInstance()->getHubUrls(recipient);
			if(hubs.size() == 1) {
				hubUrl = hubs.front();
			}
		}
	}
	if(hubUrl.empty()) {
		JsonUtil::throwError("hub_url", JsonException::ERROR_INVALID, "A temporary share is for the users of one hub");
	}

	const auto path = request.getSession()->getServer()->getTempFiles().getPath(fileId);
	if(path.empty() || File::getSize(path) < 0) {
		JsonUtil::throwError("file_id", JsonException::ERROR_INVALID, "Source file was not found");
	}

	auto sm = ShareManager::getInstance();
	if(!sm) {
		throw RequestException(status::service_unavailable, "The share isn't available");
	}

	// Hashing takes as long as the file is big: the answer comes when it is done.
	auto complete = request.defer();
	sm->prepareChatAttachment(path, hubUrl, recipient, [complete, name, hubUrl, recipient](ShareManager::ChatAttachmentResult result) {
		if(!result.attachment) {
			complete(status::internal_server_error, json(), ApiRequest::toResponseErrorStr(
				result.error.empty() ? "The file could not be shared" : "Failed to share the file: " + result.error));
			return;
		}

		const auto& attachment = *result.attachment;
		json item;
		if(auto sm = ShareManager::getInstance()) {
			const auto key = Util::hubUrlKey(hubUrl);
			for(const auto& t: sm->getTempShares()) {
				if(t.tth == attachment.tth && Util::stricmp(t.realPath, attachment.realPath) == 0 && t.hubKey == key && t.recipient == recipient) {
					item = serializeTempShare(t);
					break;
				}
			}
		}

		complete(status::ok, {
			{ "magnet", RichText::makeAttachmentMagnet(name, attachment.tth.toBase32(), attachment.size) },
			{ "item", item }
		}, json());
	});
	return status::deferred;
}

int ShareApi::handleRemoveTempShare(ApiRequest& request) {
	const auto id = request.getTokenParam();
	auto sm = ShareManager::getInstance();
	if(sm) {
		for(const auto& t: sm->getTempShares()) {
			if(!t.exactOnly && serializeTempShare(t)["id"].get<uint32_t>() == id) {
				if(sm->removeTempShare(t.realPath, t.tth, t.hubUrl, t.recipient)) {
					return status::no_content;
				}
			}
		}
	}

	request.setResponseErrorStr("Temp share item " + request.getStringParam("id_param") + " was not found");
	return status::bad_request;
}

int ShareApi::handleUnsupported(ApiRequest& request) {
	request.setResponseErrorStr("This action isn't available in this client");
	return status::not_implemented;
}

void ShareApi::on(ShareManagerListener::RefreshStarted, bool full) noexcept {
	const auto id = ++lastTask;
	lastFull = full;
	strand.post([this, id, full] {
		maybeSend("share_refresh_started", [&] { return json({ { "task", serializeTask(id, full, true) } }); });
	});
}

void ShareApi::on(ShareManagerListener::TempSharesChanged) noexcept {
	strand.post([this] { sendTempShareChanges(); });
}

void ShareApi::sendTempShareChanges() {
	auto sm = ShareManager::getInstance();
	if(!sm) {
		return;
	}

	std::map<uint32_t, json> current;
	for(const auto& t: sm->getTempShares()) {
		auto item = serializeTempShare(t);
		current[item["id"].get<uint32_t>()] = item;
	}

	for(const auto& old: knownTempShares) {
		if(!current.count(old.first)) {
			maybeSend("share_temp_item_removed", [&] { return old.second; });
		}
	}
	for(const auto& now: current) {
		if(!knownTempShares.count(now.first)) {
			maybeSend("share_temp_item_added", [&] { return now.second; });
		}
	}
	knownTempShares.swap(current);
}

void ShareApi::on(ShareManagerListener::RefreshCompleted) noexcept {
	const auto id = lastTask.load();
	const auto full = lastFull.load();
	const auto sm = ShareManager::getInstance();
	const bool canceled = sm && sm->wasRefreshAborted();
	strand.post([this, id, full, canceled] {
		maybeSend("share_refresh_completed", [&] {
			return json({
				{ "task", serializeTask(id, full, false, canceled) },
				{ "results", {
					{ "directory_counts", { { "skipped", 0 }, { "existing", 0 }, { "new", 0 } } },
					{ "file_counts", { { "skipped", 0 }, { "existing", 0 }, { "new", 0 } } },
					{ "hash_bytes_queued", 0 }
				} }
			});
		});
	});
}

}
}
