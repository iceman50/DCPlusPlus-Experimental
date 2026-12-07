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
#include <dcpp/web/modules/HistoryApi.h>

#include <dcpp/hub/ClientManager.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/modules/UserUtils.h>

namespace dcpp {
namespace web {

HistoryApi::HistoryApi(Session* s) : ApiModule(s) {
	handler(Access::ANY, METHOD_GET, { Param::exact("strings"), Param::any("history_type") }, &HistoryApi::handleGetStrings);
	handler(Access::SETTINGS_EDIT, METHOD_DELETE, { Param::exact("strings"), Param::any("history_type") }, &HistoryApi::handleDeleteStrings);
	handler(Access::ANY, METHOD_POST, { Param::exact("strings"), Param::any("history_type") }, &HistoryApi::handlePostString);

	handler(Access::ANY, METHOD_GET, { Param::exact("sessions"), Param::any("history_type"), Param::number("max_count") }, &HistoryApi::handleGetRecents);
	handler(Access::ANY, METHOD_POST, { Param::exact("sessions"), Param::any("history_type"), Param::exact("search") }, &HistoryApi::handleSearchRecents);
	handler(Access::SETTINGS_EDIT, METHOD_DELETE, { Param::exact("sessions"), Param::any("history_type") }, &HistoryApi::handleClearRecents);
}

HistoryApi::~HistoryApi() { }

HistoryStore& HistoryApi::store() const {
	return session->getServer()->getHistory();
}

HistoryStore::StringType HistoryApi::getStringType(ApiRequest& request) const {
	const auto& name = request.getStringParam("history_type");
	HistoryStore::StringType type;
	if(!HistoryStore::parseStringType(name, type)) {
		throw RequestException(status::bad_request, "Invalid string history type " + name);
	}
	return type;
}

HistoryStore::RecentType HistoryApi::getRecentType(ApiRequest& request) const {
	const auto& name = request.getStringParam("history_type");
	HistoryStore::RecentType type;
	if(!HistoryStore::parseRecentType(name, type)) {
		throw RequestException(status::bad_request, "Invalid entry history type " + name);
	}
	return type;
}

int HistoryApi::handleGetStrings(ApiRequest& request) {
	request.setResponseBody(store().getStrings(getStringType(request)));
	return status::ok;
}

int HistoryApi::handlePostString(ApiRequest& request) {
	const auto type = getStringType(request);
	store().addString(type, JsonUtil::getField<std::string>("string", request.getRequestBody(), false));
	return status::no_content;
}

int HistoryApi::handleDeleteStrings(ApiRequest& request) {
	store().clearStrings(getStringType(request));
	return status::no_content;
}

json HistoryApi::serializeRecent(const HistoryStore::Recent& r) {
	json user;
	if(!r.cid.empty() && ApiModule::Param::base32("cid").matches(r.cid)) {
		if(auto u = ClientManager::getInstance()->findUser(CID(r.cid))) {
			user = UserUtils::serializeHintedUser(u, r.hubUrl);
		}
	}

	return {
		{ "name", r.name },
		{ "description", r.description },
		{ "hub_url", r.hubUrl },
		{ "last_opened", r.lastOpened },
		{ "user", user }
	};
}

int HistoryApi::handleGetRecents(ApiRequest& request) {
	const auto type = getRecentType(request);
	const auto max = static_cast<size_t>(request.getRangeParam("max_count"));

	auto list = json::array();
	for(const auto& r: store().getRecents(type)) {
		if(list.size() >= max) {
			break;
		}
		list.push_back(serializeRecent(r));
	}

	request.setResponseBody(list);
	return status::ok;
}

int HistoryApi::handleSearchRecents(ApiRequest& request) {
	const auto type = getRecentType(request);
	const auto& body = request.getRequestBody();
	const auto pattern = JsonUtil::getField<std::string>("pattern", body);
	const auto maxResults = JsonUtil::getField<size_t>("max_results", body);

	auto list = json::array();
	for(const auto& r: store().searchRecents(type, pattern, maxResults)) {
		list.push_back(serializeRecent(r));
	}

	request.setResponseBody(list);
	return status::ok;
}

int HistoryApi::handleClearRecents(ApiRequest& request) {
	store().clearRecents(getRecentType(request));
	return status::no_content;
}

}
}
