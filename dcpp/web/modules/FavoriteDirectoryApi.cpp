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
#include <dcpp/web/modules/FavoriteDirectoryApi.h>

#include <dcpp/core/io/File.h>
#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/hash/value/MerkleTree.h>
#include <dcpp/hash/value/TigerHash.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/web/api/CoreCall.h>

#include <algorithm>
#include <map>

namespace dcpp {
namespace web {

namespace {

std::string withSeparator(std::string path) {
	if(!path.empty() && path.back() != PATH_SEPARATOR && path.back() != '/') {
		path += PATH_SEPARATOR;
	}
	return path;
}

/** The name a directory gets when the request gives none: its last folder. */
std::string defaultName(const std::string& path) {
	auto trimmed = path;
	while(!trimmed.empty() && (trimmed.back() == PATH_SEPARATOR || trimmed.back() == '/')) {
		trimmed.pop_back();
	}
	const auto slash = trimmed.find_last_of("/\\");
	return slash == std::string::npos ? trimmed : trimmed.substr(slash + 1);
}

/** The stored directory with the id. @throws RequestException (404) */
StringPair findById(const std::string& id) {
	for(const auto& d: FavoriteManager::getInstance()->getFavoriteDirs()) {
		if(FavoriteDirectoryApi::makeId(d.first) == id) {
			return d;
		}
	}
	throw RequestException(status::not_found, "Favorite directory " + id + " was not found");
}

}

FavoriteDirectoryApi::FavoriteDirectoryApi(Session* s) : SubscribableApiModule(s, Access::ANY) {
	createSubscriptions({ "favorite_directories_updated" });

	handler(Access::ANY, METHOD_GET, { Param::exact("grouped_paths") }, &FavoriteDirectoryApi::handleGetGroupedDirectories);
	handler(Access::ANY, METHOD_GET, {}, &FavoriteDirectoryApi::handleGetDirectories);

	handler(Access::SETTINGS_EDIT, METHOD_POST, {}, &FavoriteDirectoryApi::handleAddDirectory);
	handler(Access::ANY, METHOD_GET, { Param::base32("id_param") }, &FavoriteDirectoryApi::handleGetDirectory);
	handler(Access::SETTINGS_EDIT, METHOD_PATCH, { Param::base32("id_param") }, &FavoriteDirectoryApi::handleUpdateDirectory);
	handler(Access::SETTINGS_EDIT, METHOD_DELETE, { Param::base32("id_param") }, &FavoriteDirectoryApi::handleRemoveDirectory);

	if(auto fm = FavoriteManager::getInstance()) {
		fm->addListener(this);
	}
}

FavoriteDirectoryApi::~FavoriteDirectoryApi() {
	if(auto fm = FavoriteManager::getInstance()) {
		fm->removeListener(this);
	}
}

std::string FavoriteDirectoryApi::makeId(const std::string& path) {
	const auto lower = Text::toLower(path);
	TigerHash hash;
	hash.update(lower.data(), lower.size());
	return TTHValue(hash.finalize()).toBase32();
}

json FavoriteDirectoryApi::serializeDirectory(const StringPair& d) {
	return { { "id", makeId(d.first) }, { "name", d.second }, { "path", d.first } };
}

json FavoriteDirectoryApi::serializeDirectories() {
	auto list = json::array();
	for(const auto& d: FavoriteManager::getInstance()->getFavoriteDirs()) {
		list.push_back(serializeDirectory(d));
	}
	return list;
}

int FavoriteDirectoryApi::handleGetGroupedDirectories(ApiRequest& request) {
	return answerFromCore(request, []() -> json {
		std::map<std::string, std::vector<std::string>> grouped;
		for(const auto& d: FavoriteManager::getInstance()->getFavoriteDirs()) {
			grouped[d.second].push_back(d.first);
		}

		auto list = json::array();
		for(const auto& g: grouped) {
			list.push_back({ { "name", g.first }, { "paths", g.second } });
		}
		return list;
	});
}

int FavoriteDirectoryApi::handleGetDirectories(ApiRequest& request) {
	return answerFromCore(request, []() -> json { return serializeDirectories(); });
}

int FavoriteDirectoryApi::handleAddDirectory(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto path = withSeparator(JsonUtil::getField<std::string>("path", body, false));
	if(!File::isAbsolute(path)) {
		JsonUtil::throwError("path", JsonException::ERROR_INVALID, "The path must be absolute");
	}

	const auto name = JsonUtil::getOptionalFieldDefault<std::string>("name", body, defaultName(path));
	if(name.empty()) {
		JsonUtil::throwError("name", JsonException::ERROR_INVALID, "Field can't be empty");
	}

	return answerFromCore(request, [path, name]() -> json {
		auto fm = FavoriteManager::getInstance();
		for(const auto& d: fm->getFavoriteDirs()) {
			if(Util::stricmp(d.first, path) == 0) {
				JsonUtil::throwError("path", JsonException::ERROR_EXISTS, "Path exists already");
			}
			if(Util::stricmp(d.second, name) == 0) {
				JsonUtil::throwError("name", JsonException::ERROR_EXISTS, "A directory with this name exists already");
			}
		}

		if(!fm->addFavoriteDir(path, name)) {
			// A folder inside or around a saved one.
			JsonUtil::throwError("path", JsonException::ERROR_EXISTS, "The path overlaps a favorite directory");
		}
		return serializeDirectory({ path, name });
	});
}

int FavoriteDirectoryApi::handleGetDirectory(ApiRequest& request) {
	const auto id = request.getStringParam("id_param");
	return answerFromCore(request, [id]() -> json { return serializeDirectory(findById(id)); });
}

int FavoriteDirectoryApi::handleUpdateDirectory(ApiRequest& request) {
	const auto id = request.getStringParam("id_param");
	const auto name = JsonUtil::getOptionalField<std::string>("name", request.getRequestBody());
	return answerFromCore(request, [id, name]() -> json {
		auto d = findById(id);
		if(name && *name != d.second) {
			auto fm = FavoriteManager::getInstance();
			for(const auto& other: fm->getFavoriteDirs()) {
				if(Util::stricmp(other.second, *name) == 0 && Util::stricmp(other.first, d.first) != 0) {
					JsonUtil::throwError("name", JsonException::ERROR_EXISTS, "A directory with this name exists already");
				}
			}

			fm->renameFavoriteDir(d.second, *name);
			d.second = *name;
		}
		return serializeDirectory(d);
	});
}

int FavoriteDirectoryApi::handleRemoveDirectory(ApiRequest& request) {
	const auto id = request.getStringParam("id_param");
	return answerFromCore(request, [id]() -> json {
		FavoriteManager::getInstance()->removeFavoriteDir(findById(id).first);
		return json();
	});
}

void FavoriteDirectoryApi::on(FavoriteManagerListener::FavoriteDirectoriesUpdated) noexcept {
	if(!subscriptionActive("favorite_directories_updated")) {
		return;
	}

	// Called by the code that changed the list, which is the one place it can be read safely.
	const auto data = serializeDirectories();
	addAsyncTask([this, data] { maybeSend("favorite_directories_updated", [&] { return data; }); });
}

}
}
