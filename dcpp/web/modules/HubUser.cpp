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
#include <dcpp/web/modules/HubUser.h>

#include <dcpp/core/geo/GeoManager.h>
#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/hub/Client.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/user/OnlineUser.h>
#include <dcpp/util/text/StringTokenizer.h>

#include <algorithm>

namespace dcpp {
namespace web {

namespace {

std::atomic<uint32_t> tokenCounter { 1 };

}

std::string HubLabel::getName() const {
	std::lock_guard<std::mutex> l(mutex);
	return name;
}

void HubLabel::setName(const std::string& n) {
	std::lock_guard<std::mutex> l(mutex);
	name = n;
}

// ---- HubUser -------------------------------------------------------------------------------------

HubUser::Data HubUser::readData(const OnlineUser& user) {
	// Copying the identity reads it under its lock.
	const Identity id = user.getIdentity();

	Data d;
	d.cid = id.getUser()->getCID().toBase32();
	d.nick = id.getNick();
	d.description = id.getDescription();
	d.tag = id.getTag();
	d.email = id.getEmail();
	d.ip4 = id.getIp4();
	d.ip6 = id.getIp6();
	if(!d.ip4.empty()) {
		d.country4 = GeoManager::getInstance()->getCountry(d.ip4, GeoManager::V4);
	}
	if(!d.ip6.empty()) {
		d.country6 = GeoManager::getInstance()->getCountry(d.ip6, GeoManager::V6);
	}

	d.application = id.getApplication();
	d.shareSize = id.getBytesShared();
	d.uploadSpeed = Util::toInt64(id.get("US"));
	d.downloadSpeed = Util::toInt64(id.get("DS"));
	d.fileCount = Util::toInt64(id.get("SF"));
	d.slots = Util::toInt(id.get("SL"));

	StringTokenizer<std::string> supports(id.get("SU"), ',');
	for(const auto& s: supports.getTokens()) {
		if(!s.empty()) {
			d.supports.push_back(s);
		}
	}

	const auto& u = id.getUser();
	d.op = id.isOp();
	d.favorite = FavoriteManager::getInstance()->isFavoriteUser(u);
	d.hub = id.isHub();
	d.bot = id.isBot();
	d.ignored = id.noChat();
	d.self = id.isSelf();

	if(id.isBot()) d.flags.insert("bot");
	if(d.favorite) d.flags.insert("favorite");
	if(id.noChat()) d.flags.insert("ignored");
	if(id.isSelf()) d.flags.insert("self");
	if(u->isNMDC()) d.flags.insert("nmdc");
	if(id.isAway()) d.flags.insert("away");
	if(d.op) d.flags.insert("op");
	if(id.isHidden()) d.flags.insert("hidden");
	if(!id.isSelf() && !id.isTcpActive()) d.flags.insert("passive");
	return d;
}

HubUser::HubUser(const OnlineUser& user, const std::shared_ptr<HubLabel>& hub) :
	token(tokenCounter++), hub(hub), data(std::make_shared<const Data>(readData(user))) { }

HubUser::DataPtr HubUser::getData() const {
	return std::atomic_load(&data);
}

PropertyIdSet HubUser::update(const OnlineUser& user) {
	auto fresh = std::make_shared<Data>(readData(user));
	auto old = getData();

	PropertyIdSet changed;
	if(old->nick != fresh->nick) changed.insert(HubUserUtils::PROP_NICK);
	if(old->shareSize != fresh->shareSize) changed.insert(HubUserUtils::PROP_SHARED);
	if(old->description != fresh->description) changed.insert(HubUserUtils::PROP_DESCRIPTION);
	if(old->tag != fresh->tag) changed.insert(HubUserUtils::PROP_TAG);
	if(old->uploadSpeed != fresh->uploadSpeed) changed.insert(HubUserUtils::PROP_UPLOAD_SPEED);
	if(old->downloadSpeed != fresh->downloadSpeed) changed.insert(HubUserUtils::PROP_DOWNLOAD_SPEED);
	if(old->ip4 != fresh->ip4) changed.insert(HubUserUtils::PROP_IP4);
	if(old->ip6 != fresh->ip6) changed.insert(HubUserUtils::PROP_IP6);
	if(old->email != fresh->email) changed.insert(HubUserUtils::PROP_EMAIL);
	if(old->fileCount != fresh->fileCount) changed.insert(HubUserUtils::PROP_FILES);
	if(old->supports != fresh->supports) changed.insert(HubUserUtils::PROP_SUPPORTS);
	if(old->flags != fresh->flags) changed.insert(HubUserUtils::PROP_FLAGS);
	if(old->slots != fresh->slots) changed.insert(HubUserUtils::PROP_UPLOAD_SLOTS);

	if(!changed.empty()) {
		std::atomic_store(&data, std::shared_ptr<const Data>(std::move(fresh)));
	}
	return changed;
}

json HubUser::serialize() const {
	auto d = getData();
	json ret = {
		{ "id", token },
		{ "cid", d->cid },
		{ "nick", d->nick },
		{ "share_size", d->shareSize },
		{ "tag", d->tag },
		{ "upload_speed", d->uploadSpeed },
		{ "download_speed", d->downloadSpeed },
		{ "file_count", d->fileCount },
		{ "upload_slots", d->slots },
		{ "hub_session_id", hub->getId() },
		{ "hub_url", hub->getUrl() },
		{ "hub_name", hub->getName() },
		{ "supports", d->supports },
		{ "flags", d->flags },
	};

	if(!d->description.empty()) ret["description"] = d->description;
	if(!d->email.empty()) ret["email"] = d->email;
	if(!d->ip4.empty()) ret["ip4"] = HubUserUtils::serializeIp(d->ip4, d->country4);
	if(!d->ip6.empty()) ret["ip6"] = HubUserUtils::serializeIp(d->ip6, d->country6);
	return ret;
}

// ---- HubUserUtils --------------------------------------------------------------------------------

const PropertyList HubUserUtils::properties = {
	{ PROP_NICK, "nick", TYPE_TEXT, SERIALIZE_TEXT, SORT_CUSTOM },
	{ PROP_SHARED, "share_size", TYPE_SIZE, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_DESCRIPTION, "description", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_TAG, "tag", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_UPLOAD_SPEED, "upload_speed", TYPE_SPEED, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_DOWNLOAD_SPEED, "download_speed", TYPE_SPEED, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_IP4, "ip4", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_TEXT },
	{ PROP_IP6, "ip6", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_TEXT },
	{ PROP_EMAIL, "email", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_FILES, "file_count", TYPE_NUMERIC_OTHER, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_HUB_ID, "hub_session_id", TYPE_NUMERIC_OTHER, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_HUB_URL, "hub_url", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_HUB_NAME, "hub_name", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_SUPPORTS, "supports", TYPE_LIST_TEXT, SERIALIZE_CUSTOM, SORT_NONE },
	{ PROP_FLAGS, "flags", TYPE_LIST_TEXT, SERIALIZE_CUSTOM, SORT_NONE },
	{ PROP_CID, "cid", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_UPLOAD_SLOTS, "upload_slots", TYPE_NUMERIC_OTHER, SERIALIZE_NUMERIC, SORT_NUMERIC },
};

const PropertyItemHandler<HubUserPtr> HubUserUtils::propertyHandler = {
	properties,
	HubUserUtils::getStringInfo, HubUserUtils::getNumericInfo, HubUserUtils::compareUsers,
	HubUserUtils::serializeProperty, HubUserUtils::filterProperty
};

json HubUserUtils::serializeIp(const std::string& ip, const std::string& country) {
	return {
		{ "country", country },
		{ "ip", ip },
		{ "str", country.empty() ? ip : country + " (" + ip + ")" }
	};
}

json HubUserUtils::serializeProperty(const HubUserPtr& user, int property) {
	auto d = user->getData();
	switch(property) {
	case PROP_IP4: return d->ip4.empty() ? json() : serializeIp(d->ip4, d->country4);
	case PROP_IP6: return d->ip6.empty() ? json() : serializeIp(d->ip6, d->country6);
	case PROP_FLAGS: return d->flags;
	case PROP_SUPPORTS: return d->supports;
	}

	return json();
}

bool HubUserUtils::filterProperty(const HubUserPtr& user, int property, const StringMatch& textMatcher, double) {
	auto d = user->getData();
	if(property == PROP_FLAGS) {
		return d->flags.find(textMatcher.pattern) != d->flags.end();
	}

	if(property == PROP_SUPPORTS) {
		return std::find(d->supports.begin(), d->supports.end(), textMatcher.pattern) != d->supports.end();
	}

	return false;
}

int HubUserUtils::compareUsers(const HubUserPtr& a, const HubUserPtr& b, int property) {
	if(property != PROP_NICK) {
		return 0;
	}

	auto da = a->getData();
	auto db = b->getData();

	// Operators first, then (if the client sorts them so) favorites, then by name.
	if(da->op != db->op) {
		return da->op ? -1 : 1;
	}

	if(SETTING(SORT_FAVUSERS_FIRST) && da->favorite != db->favorite) {
		return da->favorite ? -1 : 1;
	}

	return Util::stricmp(da->nick, db->nick);
}

std::string HubUserUtils::getStringInfo(const HubUserPtr& user, int property) {
	auto d = user->getData();
	switch(property) {
	case PROP_NICK: return d->nick;
	case PROP_DESCRIPTION: return d->description;
	case PROP_EMAIL: return d->email;
	case PROP_TAG: return d->tag;
	case PROP_HUB_URL: return user->getHub()->getUrl();
	case PROP_HUB_NAME: return user->getHub()->getName();
	case PROP_IP4: return d->country4.empty() ? d->ip4 : d->country4 + " (" + d->ip4 + ")";
	case PROP_IP6: return d->country6.empty() ? d->ip6 : d->country6 + " (" + d->ip6 + ")";
	case PROP_CID: return d->cid;
	default: return std::string();
	}
}

double HubUserUtils::getNumericInfo(const HubUserPtr& user, int property) {
	auto d = user->getData();
	switch(property) {
	case PROP_SHARED: return static_cast<double>(d->shareSize);
	case PROP_UPLOAD_SPEED: return static_cast<double>(d->uploadSpeed);
	case PROP_DOWNLOAD_SPEED: return static_cast<double>(d->downloadSpeed);
	case PROP_FILES: return static_cast<double>(d->fileCount);
	case PROP_HUB_ID: return static_cast<double>(user->getHub()->getId());
	case PROP_UPLOAD_SLOTS: return static_cast<double>(d->slots);
	default: return 0;
	}
}

}
}
