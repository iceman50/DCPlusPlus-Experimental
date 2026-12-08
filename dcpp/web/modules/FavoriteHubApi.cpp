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

#include "stdinc.h"
#include <dcpp/web/modules/FavoriteHubApi.h>

#include <dcpp/settings/HubSettings.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/Serializer.h>
#include <dcpp/web/api/Session.h>

namespace dcpp {
namespace web {

namespace {

json serializeInt(int value) {
	return value == HubSettings::getMinInt() ? json() : json(value);
}

json serializeTribool(const tribool& value) {
	return indeterminate(value) ? json() : json(static_cast<bool>(value));
}

std::string connectStateText(int state) {
	switch(state) {
	case 2: return "Connected";
	case 1: return "Connecting";
	default: return "Disconnected";
	}
}

tribool parseTribool(const std::string& field, const json& value) {
	if(value.is_null()) {
		return tribool(indeterminate);
	}

	if(!value.is_boolean()) {
		JsonUtil::throwError(field, JsonException::ERROR_INVALID, "Field must be a boolean or null");
	}
	return tribool(value.get<bool>());
}

int parseConnectionMode(const std::string& field, const json& value) {
	if(value.is_null()) {
		return HubSettings::getMinInt();
	}

	if(!value.is_number_integer()) {
		JsonUtil::throwError(field, JsonException::ERROR_INVALID, "Field must be a number or null");
	}

	const auto mode = value.get<int64_t>();
	// The "undefined" number of the reference API means the same as null.
	if(mode == static_cast<int64_t>(HubSettings::getMinInt())) {
		return HubSettings::getMinInt();
	}

	JsonUtil::validateRange(field, mode, SettingsManager::INCOMING_DISABLED, SettingsManager::INCOMING_PASSIVE);
	return static_cast<int>(mode);
}

}

// ---- FavoriteHubUtils ----------------------------------------------------------------------------

const PropertyList FavoriteHubUtils::properties = {
	{ PROP_NAME, "name", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_HUB_URL, "hub_url", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_HUB_DESCRIPTION, "hub_description", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_AUTO_CONNECT, "auto_connect", TYPE_NUMERIC_OTHER, SERIALIZE_BOOL, SORT_NUMERIC },
	{ PROP_SHARE_PROFILE, "share_profile", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_TEXT },
	{ PROP_CONNECT_STATE, "connect_state", TYPE_NUMERIC_OTHER, SERIALIZE_CUSTOM, SORT_NUMERIC },

	{ PROP_NICK, "nick", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_HAS_PASSWORD, "has_password", TYPE_NUMERIC_OTHER, SERIALIZE_BOOL, SORT_NUMERIC },
	{ PROP_USER_DESCRIPTION, "user_description", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_NMDC_ENCODING, "nmdc_encoding", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_AWAY_MESSAGE, "away_message", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },

	{ PROP_CONN_MODE4, "connection_mode_v4", TYPE_NUMERIC_OTHER, SERIALIZE_CUSTOM, SORT_NUMERIC },
	{ PROP_CONN_MODE6, "connection_mode_v6", TYPE_NUMERIC_OTHER, SERIALIZE_CUSTOM, SORT_NUMERIC },
	{ PROP_IP4, "connection_ip_v4", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_IP6, "connection_ip_v6", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },

	{ PROP_SHOW_JOINS, "show_joins", TYPE_NUMERIC_OTHER, SERIALIZE_CUSTOM, SORT_NUMERIC },
	{ PROP_FAV_SHOW_JOINS, "fav_show_joins", TYPE_NUMERIC_OTHER, SERIALIZE_CUSTOM, SORT_NUMERIC },
	{ PROP_CHAT_NOTIFY, "use_main_chat_notify", TYPE_NUMERIC_OTHER, SERIALIZE_CUSTOM, SORT_NUMERIC },
	{ PROP_LOG_HUB_CHAT, "log_main", TYPE_NUMERIC_OTHER, SERIALIZE_CUSTOM, SORT_NUMERIC }
};

const PropertyItemHandler<FavoriteHubItem::Ptr> FavoriteHubUtils::propertyHandler = {
	properties,
	FavoriteHubUtils::getStringInfo, FavoriteHubUtils::getNumericInfo, FavoriteHubUtils::compareItems,
	FavoriteHubUtils::serializeProperty, FavoriteHubUtils::filterItem
};

json FavoriteHubUtils::serializeProperty(const FavoriteHubItem::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_SHARE_PROFILE:
		// This client has a set of shared folders per favorite instead of numbered share profiles.
		return { { "id", nullptr }, { "str", d->hasShareProfile ? "Custom" : "" } };
	case PROP_CONNECT_STATE: {
		const auto s = item->getConnectState();
		return { { "id", s.state }, { "str", connectStateText(s.state) }, { "current_hub_id", s.hubId } };
	}
	case PROP_CONN_MODE4: return serializeInt(d->connectionMode4);
	case PROP_CONN_MODE6: return serializeInt(d->connectionMode6);
	case PROP_SHOW_JOINS: return serializeTribool(d->showJoins);
	case PROP_FAV_SHOW_JOINS: return serializeTribool(d->favShowJoins);
	case PROP_LOG_HUB_CHAT: return serializeTribool(d->logMain);
	// Not a per favorite setting in this client.
	case PROP_CHAT_NOTIFY: return json();
	}

	return json();
}

std::string FavoriteHubUtils::getStringInfo(const FavoriteHubItem::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_NAME: return d->name;
	case PROP_HUB_URL: return d->server;
	case PROP_HUB_DESCRIPTION: return d->description;
	case PROP_NICK: return d->nick;
	case PROP_USER_DESCRIPTION: return d->userDescription;
	case PROP_NMDC_ENCODING: return d->encoding;
	case PROP_IP4: return d->ip4;
	case PROP_IP6: return d->ip6;
	case PROP_SHARE_PROFILE: return d->hasShareProfile ? "Custom" : "";
	default: return std::string();
	}
}

double FavoriteHubUtils::getNumericInfo(const FavoriteHubItem::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_HAS_PASSWORD: return d->hasPassword ? 1 : 0;
	case PROP_CONN_MODE4: return d->connectionMode4;
	case PROP_CONN_MODE6: return d->connectionMode6;
	case PROP_SHOW_JOINS: return toInt(d->showJoins);
	case PROP_FAV_SHOW_JOINS: return toInt(d->favShowJoins);
	case PROP_LOG_HUB_CHAT: return toInt(d->logMain);
	case PROP_CONNECT_STATE: return item->getConnectState().state;
	default: return 0;
	}
}

int FavoriteHubUtils::compareItems(const FavoriteHubItem::Ptr&, const FavoriteHubItem::Ptr&, int) {
	return 0;
}

bool FavoriteHubUtils::filterItem(const FavoriteHubItem::Ptr&, int, const StringMatch&, double) {
	return false;
}

// ---- FavoriteHubApi ------------------------------------------------------------------------------

FavoriteHubApi::FavoriteHubApi(Session* s) : SubscribableApiModule(s, Access::FAVORITE_HUBS_VIEW), strand(*this),
	view("favorite_hub_view", this, FavoriteHubUtils::propertyHandler, [this] { return getService().getItems(); })
{
	createSubscriptions({ "favorite_hub_created", "favorite_hub_updated", "favorite_hub_removed" });

	handler(Access::FAVORITE_HUBS_VIEW, METHOD_GET, { Param::number("start_pos"), Param::number("max_count") }, &FavoriteHubApi::handleGetHubs);
	handler(Access::FAVORITE_HUBS_EDIT, METHOD_POST, {}, &FavoriteHubApi::handleAddHub);
	handler(Access::FAVORITE_HUBS_EDIT, METHOD_DELETE, { Param::number("id_param") }, &FavoriteHubApi::handleRemoveHub);
	handler(Access::FAVORITE_HUBS_EDIT, METHOD_PATCH, { Param::number("id_param") }, &FavoriteHubApi::handleUpdateHub);
	handler(Access::FAVORITE_HUBS_VIEW, METHOD_GET, { Param::number("id_param") }, &FavoriteHubApi::handleGetHub);

	getService().addListener(this);
}

FavoriteHubApi::~FavoriteHubApi() {
	getService().removeListener(this);
}

FavoriteHubService& FavoriteHubApi::getService() const noexcept {
	return session->getServer()->getFavoriteHubs();
}

json FavoriteHubApi::serialize(const FavoriteHubItem::Ptr& item) {
	return Serializer::serializeItem(item, FavoriteHubUtils::propertyHandler);
}

int FavoriteHubApi::handleGetHubs(ApiRequest& request) {
	const auto start = static_cast<size_t>(request.getRangeParam("start_pos"));
	const auto count = static_cast<size_t>(request.getRangeParam("max_count"));

	auto list = json::array();
	const auto items = getService().getItems();
	for(size_t i = start; i < items.size() && list.size() < count; ++i) {
		list.push_back(serialize(items[i]));
	}

	request.setResponseBody(list);
	return status::ok;
}

int FavoriteHubApi::handleGetHub(ApiRequest& request) {
	auto item = getService().find(static_cast<uint32_t>(request.getTokenParam()));
	if(!item) {
		request.setResponseErrorStr("Favorite hub " + request.getStringParam("id_param") + " was not found");
		return status::not_found;
	}

	request.setResponseBody(serialize(item));
	return status::ok;
}

FavoriteHubUpdate FavoriteHubApi::readUpdate(const json& body) {
	FavoriteHubUpdate u;
	if(!body.is_object()) {
		JsonUtil::throwError("", JsonException::ERROR_INVALID, "The request body must be an object");
	}

	for(const auto& i: body.items()) {
		const auto& key = i.key();
		const auto& value = i.value();
		auto text = [&] { return JsonUtil::parseValue<std::string>(key, value, true); };

		if(key == "name") u.name = text();
		else if(key == "hub_url") u.server = text();
		else if(key == "hub_description") u.description = text();
		else if(key == "password") u.password = text();
		else if(key == "nick") u.nick = text();
		else if(key == "user_description") u.userDescription = text();
		else if(key == "nmdc_encoding") u.encoding = text();
		else if(key == "connection_ip_v4") u.ip4 = text();
		else if(key == "connection_ip_v6") u.ip6 = text();
		else if(key == "connection_mode_v4") u.connectionMode4 = parseConnectionMode(key, value);
		else if(key == "connection_mode_v6") u.connectionMode6 = parseConnectionMode(key, value);
		else if(key == "show_joins") u.showJoins = parseTribool(key, value);
		else if(key == "fav_show_joins") u.favShowJoins = parseTribool(key, value);
		else if(key == "log_main") u.logMain = parseTribool(key, value);
		else if(key == "share_profile") {
			// Numbered share profiles don't exist here; the default is the only one that can be named.
			if(!value.is_null() && !(value.is_number_integer() && value.get<int64_t>() == static_cast<int64_t>(HubSettings::getMinInt()))) {
				JsonUtil::throwError(key, JsonException::ERROR_INVALID, "Share profiles aren't supported by this client; the shared folders of a favorite hub are set in the favorite hub's properties");
			}
		}
		// auto_connect, away_message and use_main_chat_notify aren't settings of a favorite hub in this
		// client; they are accepted and have no effect so that the web interface's forms still save.
	}
	return u;
}

int FavoriteHubApi::handleAddHub(ApiRequest& request) {
	const auto update = readUpdate(request.getRequestBody());
	return answerFromCore(request, [this, keep = request.getSession(), update]() -> json {
		return serialize(getService().add(update));
	});
}

int FavoriteHubApi::handleUpdateHub(ApiRequest& request) {
	const auto id = static_cast<uint32_t>(request.getTokenParam());
	const auto update = readUpdate(request.getRequestBody());
	return answerFromCore(request, [this, keep = request.getSession(), id, update]() -> json {
		return serialize(getService().edit(id, update));
	});
}

int FavoriteHubApi::handleRemoveHub(ApiRequest& request) {
	const auto id = static_cast<uint32_t>(request.getTokenParam());
	return answerFromCore(request, [this, keep = request.getSession(), id]() -> json {
		if(!getService().remove(id)) {
			throw RequestException(status::not_found, "Favorite hub " + std::to_string(id) + " was not found");
		}
		return json();
	});
}

void FavoriteHubApi::on(FavoriteHubServiceListener::Added, const FavoriteHubItem::Ptr& item) noexcept {
	strand.post([this, item] {
		view.onItemAdded(item);
		maybeSend("favorite_hub_created", [&] { return serialize(item); });
	});
}

void FavoriteHubApi::on(FavoriteHubServiceListener::Removed, const FavoriteHubItem::Ptr& item) noexcept {
	strand.post([this, item] {
		view.onItemRemoved(item);
		maybeSend("favorite_hub_removed", [&] { return serialize(item); });
	});
}

void FavoriteHubApi::on(FavoriteHubServiceListener::Updated, const FavoriteHubItem::Ptr& item, bool connectStateOnly) noexcept {
	strand.post([this, item, connectStateOnly] {
		view.onItemUpdated(item, connectStateOnly ? PropertyIdSet{ FavoriteHubUtils::PROP_CONNECT_STATE } : toPropertyIdSet(FavoriteHubUtils::properties));
		maybeSend("favorite_hub_updated", [&] { return serialize(item); });
	});
}

}
}
