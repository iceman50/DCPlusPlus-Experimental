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
#include <dcpp/web/modules/ShareProfileApi.h>

#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>

#include <algorithm>

namespace dcpp {
namespace web {

ShareProfileApi::ShareProfileApi(Session* s) : SubscribableApiModule(s, Access::ANY) {
	// Profiles follow the favorite hubs' share settings, which this module doesn't report as changes.
	createSubscriptions({ "share_profile_added", "share_profile_updated", "share_profile_removed" });

	handler(Access::ANY, METHOD_GET, {}, &ShareProfileApi::handleGetProfiles);
	handler(Access::ANY, METHOD_GET, { Param::number("id_param") }, &ShareProfileApi::handleGetProfile);
	handler(Access::ANY, METHOD_GET, { Param::exact("default") }, &ShareProfileApi::handleGetDefaultProfile);

	handler(Access::SHARE_EDIT, METHOD_POST, {}, &ShareProfileApi::handleUnsupported);
	handler(Access::SHARE_EDIT, METHOD_PATCH, { Param::number("id_param") }, &ShareProfileApi::handleUnsupported);
	handler(Access::SHARE_EDIT, METHOD_DELETE, { Param::number("id_param") }, &ShareProfileApi::handleUnsupported);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::number("id_param"), Param::exact("default") }, &ShareProfileApi::handleSetDefaultProfile);
}

int ShareProfileApi::idOf(const std::set<std::string>& directories) {
	// The same folders are the same profile on every run: the id comes from them (FNV-1a), never 0 (the default).
	uint32_t hash = 2166136261u;
	for(const auto& d: directories) {
		for(unsigned char c: Text::toLower(d)) {
			hash = (hash ^ c) * 16777619u;
		}
		hash = (hash ^ '|') * 16777619u;
	}

	const auto id = static_cast<int>(hash & 0x7fffffff);
	return id == DEFAULT_PROFILE ? 1 : id;
}

std::string ShareProfileApi::nameOf(const std::set<std::string>& directories) {
	std::set<std::string> names;
	if(auto sm = ShareManager::getInstance()) {
		for(const auto& d: sm->getDirectories()) {
			if(std::any_of(directories.begin(), directories.end(), [&d](const std::string& path) { return Util::stricmp(path, d.second) == 0; })) {
				names.insert(d.first);
			}
		}
	}

	std::string ret;
	for(const auto& n: names) {
		if(!ret.empty()) {
			ret += ", ";
		}
		ret += n;
	}
	return ret.empty() ? "Nothing shared" : ret;
}

std::vector<ShareProfileApi::Custom> ShareProfileApi::getCustomProfiles() {
	std::vector<Custom> ret;
	if(auto fm = FavoriteManager::getInstance()) {
		for(const auto& p: fm->getShareProfileSummaries()) {
			Custom c;
			c.id = idOf(p.first);
			c.name = nameOf(p.first);
			c.directories = p.first;
			c.hubUrl = p.second.empty() ? std::string() : p.second.front();
			// Folders that make different sets of the same id are one profile too.
			if(std::none_of(ret.begin(), ret.end(), [&c](const Custom& o) { return o.id == c.id; })) {
				ret.push_back(std::move(c));
			}
		}
	}
	return ret;
}

json ShareProfileApi::serializeProfile() {
	int64_t size = 0;
	size_t files = 0;
	if(auto sm = ShareManager::getInstance()) {
		size = sm->getShareSize();
		files = sm->getSharedFiles();
	}

	return {
		{ "id", DEFAULT_PROFILE },
		{ "name", "Default" },
		{ "str", "Default" },
		{ "default", true },
		{ "size", size },
		{ "files", files }
	};
}

json ShareProfileApi::serializeCustom(const Custom& profile) {
	int64_t size = 0;
	size_t files = 0;
	if(auto sm = ShareManager::getInstance()) {
		size = sm->getShareSizeForHub(profile.hubUrl);
		files = sm->getSharedFiles(profile.hubUrl);
	}

	return {
		{ "id", profile.id },
		{ "name", profile.name },
		{ "str", profile.name },
		{ "default", false },
		{ "size", size },
		{ "files", files }
	};
}

json ShareProfileApi::serializeProfileSimple() {
	return { { "id", DEFAULT_PROFILE }, { "str", "Default" } };
}

json ShareProfileApi::serializeProfileSimple(const std::string& hubUrl) {
	std::set<std::string> directories;
	if(!hubUrl.empty()) {
		if(auto fm = FavoriteManager::getInstance(); fm && fm->getHubShareDirectories(hubUrl, directories)) {
			return { { "id", idOf(directories) }, { "str", nameOf(directories) } };
		}
	}
	return serializeProfileSimple();
}

json ShareProfileApi::serializeRootProfiles(const std::string& realPath) {
	auto ret = json::array({ serializeProfileSimple() });
	for(const auto& c: getCustomProfiles()) {
		if(std::any_of(c.directories.begin(), c.directories.end(), [&](const std::string& d) { return Util::stricmp(d, realPath) == 0; })) {
			ret.push_back({ { "id", c.id }, { "str", c.name } });
		}
	}
	return ret;
}

bool ShareProfileApi::isProfile(int id) {
	if(id == DEFAULT_PROFILE) {
		return true;
	}

	const auto customs = getCustomProfiles();
	return std::any_of(customs.begin(), customs.end(), [id](const Custom& c) { return c.id == id; });
}

bool ShareProfileApi::isRootInProfile(const std::string& realPath, int id) {
	if(id == DEFAULT_PROFILE) {
		return true;
	}

	for(const auto& c: getCustomProfiles()) {
		if(c.id == id) {
			return std::any_of(c.directories.begin(), c.directories.end(), [&](const std::string& d) { return Util::stricmp(d, realPath) == 0; });
		}
	}
	return false;
}

int ShareProfileApi::handleGetProfiles(ApiRequest& request) {
	auto list = json::array({ serializeProfile() });
	for(const auto& c: getCustomProfiles()) {
		list.push_back(serializeCustom(c));
	}

	request.setResponseBody(list);
	return status::ok;
}

int ShareProfileApi::handleGetProfile(ApiRequest& request) {
	const auto id = request.getTokenParam();
	if(id == static_cast<size_t>(DEFAULT_PROFILE)) {
		request.setResponseBody(serializeProfile());
		return status::ok;
	}

	for(const auto& c: getCustomProfiles()) {
		if(static_cast<size_t>(c.id) == id) {
			request.setResponseBody(serializeCustom(c));
			return status::ok;
		}
	}

	throw RequestException(status::not_found, "Share profile " + request.getStringParam("id_param") + " was not found");
}

int ShareProfileApi::handleGetDefaultProfile(ApiRequest& request) {
	request.setResponseBody(serializeProfile());
	return status::ok;
}

int ShareProfileApi::handleSetDefaultProfile(ApiRequest& request) {
	const auto id = request.getTokenParam();
	if(id == static_cast<size_t>(DEFAULT_PROFILE)) {
		return status::no_content;
	}

	if(isProfile(static_cast<int>(id))) {
		request.setResponseErrorStr("The default profile is the whole share; it can't be changed");
		return status::not_implemented;
	}

	throw RequestException(status::not_found, "Share profile " + request.getStringParam("id_param") + " was not found");
}

int ShareProfileApi::handleUnsupported(ApiRequest& request) {
	request.setResponseErrorStr("Share profiles are made from the share settings of the favorite hubs; change them there");
	return status::not_implemented;
}

}
}
