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
#include <dcpp/web/modules/UserUtils.h>

#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/hub/Client.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/user/OnlineUser.h>
#include <dcpp/web/api/ApiModule.h>

namespace dcpp {
namespace web {

UserUtils::UserInput UserUtils::readUser(const json& body, const std::string& field) {
	const auto& userJson = JsonUtil::rawField(field, body, true);
	const auto cid = JsonUtil::getField<std::string>("cid", userJson, false);
	if(!ApiModule::Param::base32("cid").matches(cid)) {
		JsonUtil::throwError(field, JsonException::ERROR_INVALID, "Invalid CID");
	}

	UserInput ret;
	ret.hubUrl = JsonUtil::getOptionalFieldDefault<std::string>("hub_url", userJson, std::string());
	ret.user = ClientManager::getInstance()->findUser(CID(cid));
	if(!ret.user) {
		throw RequestException(status::not_found, "User " + cid + " was not found");
	}
	return ret;
}

std::string UserUtils::joinList(const std::vector<std::string>& list) {
	std::string ret;
	for(const auto& s: list) {
		if(!ret.empty()) {
			ret += ", ";
		}
		ret += s;
	}
	return ret;
}

std::set<std::string> UserUtils::getUserFlags(const UserPtr& user) {
	std::set<std::string> flags;
	auto cm = ClientManager::getInstance();

	if(user == cm->getMe()) {
		flags.insert("self");
	}

	if(user->isNMDC()) {
		flags.insert("nmdc");
	}

	if(!user->isOnline()) {
		flags.insert("offline");
	}

	if(FavoriteManager::getInstance()->isFavoriteUser(user)) {
		flags.insert("favorite");
	}

	for(const auto& identity: cm->getIdentities(user)) {
		if(identity.isBot()) {
			flags.insert("bot");
		}

		if(identity.noChat()) {
			flags.insert("ignored");
		}
	}

	return flags;
}

void UserUtils::appendIdentityFlags(const Identity& identity, std::set<std::string>& flags) {
	if(identity.isAway()) flags.insert("away");
	if(identity.isOp()) flags.insert("op");
	if(identity.isHidden()) flags.insert("hidden");
	if(identity.isBot()) flags.insert("bot");
	if(!identity.isSelf() && !identity.isTcpActive()) flags.insert("passive");
}

json UserUtils::serializeUser(const UserPtr& user) {
	auto cm = ClientManager::getInstance();
	const auto cid = user->getCID();
	return {
		{ "id", cid.toBase32() },
		{ "cid", cid.toBase32() },
		{ "nicks", joinList(cm->getNicks(cid)) },
		{ "hub_names", joinList(cm->getHubNames(cid)) },
		{ "hub_urls", cm->getHubUrls(cid) },
		{ "flags", getUserFlags(user) }
	};
}

json UserUtils::serializeHintedUser(const UserPtr& user, const std::string& hubUrl) {
	auto cm = ClientManager::getInstance();
	const auto cid = user->getCID();

	auto flags = getUserFlags(user);
	std::string nicks = joinList(cm->getNicks(cid));
	std::string hubNames = joinList(cm->getHubNames(cid));

	if(user->isOnline()) {
		auto lock = cm->lock();
		if(auto ou = cm->findOnlineUserHint(cid, hubUrl)) {
			appendIdentityFlags(ou->getIdentity(), flags);
			nicks = ou->getIdentity().getNick();
			hubNames = ou->getClient().getHubName();
		}
	}

	return {
		{ "cid", cid.toBase32() },
		{ "nicks", nicks },
		{ "hub_url", hubUrl },
		{ "hub_names", hubNames },
		{ "hub_urls", cm->getHubUrls(cid) },
		{ "flags", flags }
	};
}

}
}
