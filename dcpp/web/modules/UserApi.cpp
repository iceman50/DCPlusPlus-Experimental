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
#include <dcpp/web/modules/UserApi.h>

#include <dcpp/hub/ClientManager.h>
#include <dcpp/transfer/upload/UploadManager.h>
#include <dcpp/user/OnlineUser.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/Serializer.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/modules/HubService.h>
#include <dcpp/web/modules/UserUtils.h>

#include <algorithm>

namespace dcpp {
namespace web {

namespace {

/** The nick without a leading tag such as "[DE]" or "(Mod)" and the spaces and signs after it. */
std::string stripPrefix(const std::string& nick) {
	size_t i = 0;
	while(i < nick.size()) {
		const char c = nick[i];
		if(c == '[' || c == '(' || c == '{') {
			const char close = c == '[' ? ']' : (c == '(' ? ')' : '}');
			const auto end = nick.find(close, i);
			if(end == std::string::npos) {
				break;
			}
			i = end + 1;
		} else if(c == ' ' || c == '-' || c == '_' || c == '|' || c == '.' || c == '~') {
			i++;
		} else {
			break;
		}
	}
	return i < nick.size() ? nick.substr(i) : nick;
}

}

UserApi::UserApi(Session* s) : SubscribableApiModule(s, Access::ANY) {
	createSubscriptions({ "user_connected", "user_updated", "user_disconnected", "ignored_user_added", "ignored_user_removed" });

	// The older form of the same call.
	handler(Access::ANY, METHOD_GET, { Param::exact("user"), Param::base32("cid_param") }, &UserApi::handleGetUser);
	handler(Access::ANY, METHOD_GET, { Param::base32("cid_param") }, &UserApi::handleGetUser);
	handler(Access::ANY, METHOD_POST, { Param::exact("search_nicks") }, &UserApi::handleSearchNicks);
	handler(Access::ANY, METHOD_POST, { Param::exact("search_hinted_user") }, &UserApi::handleSearchHintedUser);

	handler(Access::SETTINGS_VIEW, METHOD_GET, { Param::exact("ignores") }, &UserApi::handleGetIgnores);
	handler(Access::SETTINGS_EDIT, METHOD_POST, { Param::exact("ignores"), Param::base32("cid_param") }, &UserApi::handleIgnore);
	handler(Access::SETTINGS_EDIT, METHOD_DELETE, { Param::exact("ignores"), Param::base32("cid_param") }, &UserApi::handleUnignore);

	handler(Access::SETTINGS_EDIT, METHOD_POST, { Param::exact("slots"), Param::base32("cid_param") }, &UserApi::handleGrantSlot);

	ClientManager::getInstance()->addListener(this);
	if(auto matches = UserMatchManager::getInstance()) {
		// Not under ignoreMutex: the listener takes it while the list of listeners is locked.
		matches->addListener(this);
		std::lock_guard<std::mutex> l(ignoreMutex);
		for(const auto& i: matches->getIgnoredUsers()) {
			ignored.emplace(i.user->getCID(), i.user);
		}
	}
}

UserApi::~UserApi() {
	if(auto matches = UserMatchManager::getInstance()) {
		matches->removeListener(this);
	}
	ClientManager::getInstance()->removeListener(this);
}

int UserApi::handleGetUser(ApiRequest& request) {
	const auto& cid = request.getStringParam("cid_param");
	auto user = ClientManager::getInstance()->findUser(CID(cid));
	if(!user) {
		request.setResponseErrorStr("User not found");
		return status::not_found;
	}

	request.setResponseBody(UserUtils::serializeUser(user));
	return status::ok;
}

int UserApi::handleSearchNicks(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto pattern = Text::toLower(JsonUtil::getField<std::string>("pattern", body));
	const auto maxResults = JsonUtil::getField<size_t>("max_results", body);
	const auto ignorePrefixes = JsonUtil::getOptionalFieldDefault<bool>("ignore_prefixes", body, true);
	const auto urls = JsonUtil::getOptionalFieldDefault<std::vector<std::string>>("hub_urls", body, std::vector<std::string>());

	auto& service = session->getServer()->getHubService();
	std::vector<HubEntry::Ptr> hubs;
	if(urls.empty()) {
		hubs = service.getHubs();
	} else {
		for(const auto& url: urls) {
			if(auto hub = service.findByUrl(url)) {
				hubs.push_back(hub);
			}
		}
	}

	// Rank: nicks that start with the pattern before the ones that only contain it.
	std::vector<std::pair<int, HubUserPtr>> found;
	for(const auto& hub: hubs) {
		for(const auto& user: hub->getUsers()) {
			const auto data = user->getData();
			if(data->hub) {
				continue;
			}

			const auto nick = Text::toLower(data->nick);
			int rank = -1;
			if(nick.compare(0, pattern.size(), pattern) == 0) {
				rank = 0;
			} else if(ignorePrefixes && Text::toLower(stripPrefix(data->nick)).compare(0, pattern.size(), pattern) == 0) {
				rank = 1;
			} else if(nick.find(pattern) != std::string::npos) {
				rank = 2;
			}

			if(rank >= 0) {
				found.emplace_back(rank, user);
			}
		}
	}

	std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

	auto list = json::array();
	for(const auto& f: found) {
		if(list.size() >= maxResults) {
			break;
		}
		list.push_back(Serializer::serializeItem(f.second, HubUserUtils::propertyHandler));
	}

	request.setResponseBody(list);
	return status::ok;
}

int UserApi::handleSearchHintedUser(ApiRequest& request) {
	const auto input = UserUtils::readUser(request.getRequestBody());
	request.setResponseBody(UserUtils::serializeHintedUser(input.user, input.hubUrl));
	return status::ok;
}

// This client ignores people with user match definitions. The ones made to ignore one user are the
// ignore list; definitions the person at the computer wrote or changed are left alone.

int UserApi::handleGetIgnores(ApiRequest& request) {
	return answerFromCore(request, []() -> json {
		auto list = json::array();
		for(const auto& i: UserMatchManager::getInstance()->getIgnoredUsers()) {
			auto user = UserUtils::serializeUser(i.user);
			if(!i.user->isOnline() && !i.nick.empty()) {
				user["nicks"] = i.nick;
			}
			// Messages that were left out aren't counted.
			list.push_back({ { "user", std::move(user) }, { "ignored_messages", 0 } });
		}
		return list;
	});
}

int UserApi::handleIgnore(ApiRequest& request) {
	auto user = ClientManager::getInstance()->findUser(CID(request.getStringParam("cid_param")));
	if(!user) {
		request.setResponseErrorStr("User not found");
		return status::not_found;
	}

	return answerFromCore(request, [user]() -> json {
		const auto hubs = ClientManager::getInstance()->getHubUrls(user->getCID());
		if(hubs.empty()) {
			throw RequestException(status::bad_request, "Only a user who is online can be ignored");
		}

		UserMatchManager::getInstance()->ignoreChat(HintedUser(user, hubs.front()), true);
		ClientManager::getInstance()->updateUsers();
		return json();
	});
}

int UserApi::handleUnignore(ApiRequest& request) {
	const CID cid(request.getStringParam("cid_param"));
	return answerFromCore(request, [cid]() -> json {
		if(!UserMatchManager::getInstance()->removeIgnore(cid)) {
			throw RequestException(status::not_found, "The user isn't on the ignore list");
		}
		return json();
	});
}

void UserApi::on(UserMatchManagerListener::ListChanged) noexcept {
	std::vector<UserPtr> added, removed;
	{
		std::lock_guard<std::mutex> l(ignoreMutex);
		std::map<CID, UserPtr> now;
		for(const auto& i: UserMatchManager::getInstance()->getIgnoredUsers()) {
			now.emplace(i.user->getCID(), i.user);
		}
		for(const auto& i: now) {
			if(!ignored.count(i.first)) {
				added.push_back(i.second);
			}
		}
		for(const auto& i: ignored) {
			if(!now.count(i.first)) {
				removed.push_back(i.second);
			}
		}
		ignored = std::move(now);
	}

	if(added.empty() && removed.empty()) {
		return;
	}

	addAsyncTask([this, added, removed] {
		for(const auto& user: added) {
			maybeSend("ignored_user_added", [&] { return UserUtils::serializeUser(user); });
		}
		for(const auto& user: removed) {
			maybeSend("ignored_user_removed", [&] { return UserUtils::serializeUser(user); });
		}
	});
}

int UserApi::handleGrantSlot(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto hubUrl = JsonUtil::getOptionalFieldDefault<std::string>("hub_url", body, std::string());
	auto user = ClientManager::getInstance()->findUser(CID(request.getStringParam("cid_param")));
	if(!user) {
		request.setResponseErrorStr("User not found");
		return status::not_found;
	}

	// The slot has no end time here: it stays until the client closes.
	return answerFromCore(request, [user, hubUrl]() -> json {
		UploadManager::getInstance()->reserveSlot(HintedUser(user, hubUrl));
		return { { "connect_result", nullptr } };
	});
}

void UserApi::on(ClientManagerListener::UserConnected, const UserPtr& user) noexcept {
	if(!subscriptionActive("user_connected")) {
		return;
	}

	addAsyncTask([this, user] {
		maybeSend("user_connected", [&] {
			return json({ { "user", UserUtils::serializeUser(user) }, { "was_offline", true } });
		});
	});
}

void UserApi::on(ClientManagerListener::UserUpdated, const OnlineUser& online) noexcept {
	if(!subscriptionActive("user_updated")) {
		return;
	}

	auto user = online.getUser();
	addAsyncTask([this, user] {
		maybeSend("user_updated", [&] { return UserUtils::serializeUser(user); });
	});
}

void UserApi::on(ClientManagerListener::UserDisconnected, const UserPtr& user) noexcept {
	if(!subscriptionActive("user_disconnected")) {
		return;
	}

	addAsyncTask([this, user] {
		maybeSend("user_disconnected", [&] {
			return json({ { "user", UserUtils::serializeUser(user) }, { "went_offline", true } });
		});
	});
}

}
}
