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
#include <dcpp/web/modules/FavoriteHubService.h>

#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/favorites/HubEntry.h>
#include <dcpp/settings/HubSettings.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/ApiRequest.h>
#include <dcpp/web/api/Json.h>

#include <algorithm>

namespace dcpp {
namespace web {

// ---- FavoriteHubItem -----------------------------------------------------------------------------

FavoriteHubItem::FavoriteHubItem(uint32_t id, const FavoriteHubEntry& entry) :
	id(id), data(std::make_shared<const Data>(readData(entry)))
{
}

FavoriteHubItem::Data FavoriteHubItem::readData(const FavoriteHubEntry& entry) {
	Data d;
	d.name = entry.getName();
	d.server = entry.getServer();
	d.description = entry.getHubDescription();
	d.hasPassword = !entry.getPassword().empty();
	d.nick = entry.get(HubSettings::Nick);
	d.userDescription = entry.get(HubSettings::Description);
	d.encoding = entry.getEncoding();
	d.ip4 = entry.get(HubSettings::UserIp);
	d.ip6 = entry.get(HubSettings::UserIp6);
	d.connectionMode4 = entry.get(HubSettings::Connection);
	d.connectionMode6 = entry.get(HubSettings::Connection6);
	d.showJoins = entry.get(HubSettings::ShowJoins);
	d.favShowJoins = entry.get(HubSettings::FavShowJoins);
	d.logMain = entry.get(HubSettings::LogMainChat);
	d.hasShareProfile = entry.hasShareProfile();
	d.keys.push_back(Util::hubUrlKey(entry.getServer()));
	for(const auto& f: entry.getFailoverServers()) {
		d.keys.push_back(Util::hubUrlKey(f));
	}
	return d;
}

FavoriteHubItem::DataPtr FavoriteHubItem::getData() const {
	std::lock_guard<std::mutex> l(mutex);
	return data;
}

FavoriteHubItem::ConnectState FavoriteHubItem::getConnectState() const {
	std::lock_guard<std::mutex> l(mutex);
	return connectState;
}

void FavoriteHubItem::setData(const FavoriteHubEntry& entry) {
	auto fresh = std::make_shared<const Data>(readData(entry));
	std::lock_guard<std::mutex> l(mutex);
	data = std::move(fresh);
}

bool FavoriteHubItem::setConnectState(const ConnectState& state) {
	std::lock_guard<std::mutex> l(mutex);
	if(connectState.state == state.state && connectState.hubId == state.hubId) {
		return false;
	}
	connectState = state;
	return true;
}

// ---- FavoriteHubService --------------------------------------------------------------------------

FavoriteHubService::FavoriteHubService(WebServerManager* server) : server(server) { }

FavoriteHubService::~FavoriteHubService() {
	stop();
}

void FavoriteHubService::start() {
	auto fm = FavoriteManager::getInstance();
	if(!fm || running.exchange(true)) {
		return;
	}

	for(auto entry: fm->getFavoriteHubs()) {
		addItem(entry);
	}

	updateConnectStates();
	fm->addListener(this);
	server->getHubService().addListener(this);
}

void FavoriteHubService::stop() {
	if(!running.exchange(false)) {
		return;
	}

	server->getHubService().removeListener(this);
	if(auto fm = FavoriteManager::getInstance()) {
		fm->removeListener(this);
	}

	std::lock_guard<std::mutex> l(mutex);
	items.clear();
	entries.clear();
}

std::vector<FavoriteHubItem::Ptr> FavoriteHubService::getItems() const {
	std::lock_guard<std::mutex> l(mutex);
	return items;
}

FavoriteHubItem::Ptr FavoriteHubService::find(uint32_t id) const {
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& i: items) {
		if(i->getToken() == id) {
			return i;
		}
	}
	return nullptr;
}

uint32_t FavoriteHubService::findIdByUrl(const std::string& url) const {
	const auto key = Util::hubUrlKey(url);
	for(const auto& i: getItems()) {
		const auto d = i->getData();
		if(std::find(d->keys.begin(), d->keys.end(), key) != d->keys.end()) {
			return i->getToken();
		}
	}
	return 0;
}

FavoriteHubEntryPtr FavoriteHubService::findEntry(uint32_t id) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = entries.find(id);
	return i == entries.end() ? nullptr : i->second;
}

FavoriteHubItem::Ptr FavoriteHubService::addItem(const FavoriteHubEntryPtr entry) {
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& e: entries) {
		if(e.second == entry) {
			return nullptr;
		}
	}

	auto item = std::make_shared<FavoriteHubItem>(nextId++, *entry);
	items.push_back(item);
	entries[item->getToken()] = entry;
	return item;
}

FavoriteHubItem::ConnectState FavoriteHubService::computeConnectState(const FavoriteHubItem& item, const std::vector<HubEntry::Ptr>& hubs) const {
	const auto d = item.getData();

	FavoriteHubItem::ConnectState best;
	for(const auto& hub: hubs) {
		if(std::find(d->keys.begin(), d->keys.end(), Util::hubUrlKey(hub->getUrl())) == d->keys.end()) {
			continue;
		}

		const auto s = hub->getSnapshot().state;
		const int state = s == HubEntry::STATE_CONNECTED ? 2 : (s == HubEntry::STATE_DISCONNECTED ? 0 : 1);
		if(state > best.state) {
			best.state = state;
			best.hubId = hub->getId();
		}
	}
	return best;
}

void FavoriteHubService::updateConnectStates() {
	const auto hubs = server->getHubService().getHubs();
	for(const auto& item: getItems()) {
		if(item->setConnectState(computeConnectState(*item, hubs))) {
			fire(FavoriteHubServiceListener::Updated(), item, true);
		}
	}
}

void FavoriteHubService::on(HubServiceListener::HubUpdated, const HubEntry::Ptr&, const std::set<std::string>& fields) noexcept {
	if(fields.count("connect_state")) {
		updateConnectStates();
	}
}

void FavoriteHubService::on(FavoriteManagerListener::FavoriteAdded, const FavoriteHubEntryPtr entry) noexcept {
	if(auto item = addItem(entry)) {
		item->setConnectState(computeConnectState(*item, server->getHubService().getHubs()));
		fire(FavoriteHubServiceListener::Added(), item);
		server->getHubService().favoriteChanged(item->getData()->keys);
	}
}

void FavoriteHubService::on(FavoriteManagerListener::FavoriteRemoved, const FavoriteHubEntryPtr entry) noexcept {
	FavoriteHubItem::Ptr item;
	{
		std::lock_guard<std::mutex> l(mutex);
		for(auto i = entries.begin(); i != entries.end(); ++i) {
			if(i->second == entry) {
				const auto id = i->first;
				entries.erase(i);
				auto it = std::find_if(items.begin(), items.end(), [id](const FavoriteHubItem::Ptr& p) { return p->getToken() == id; });
				if(it != items.end()) {
					item = *it;
					items.erase(it);
				}
				break;
			}
		}
	}

	if(item) {
		fire(FavoriteHubServiceListener::Removed(), item);
		server->getHubService().favoriteChanged(item->getData()->keys);
	}
}

void FavoriteHubService::on(FavoriteManagerListener::FavoriteUpdated, const FavoriteHubEntryPtr entry) noexcept {
	FavoriteHubItem::Ptr item;
	{
		std::lock_guard<std::mutex> l(mutex);
		for(const auto& e: entries) {
			if(e.second == entry) {
				for(const auto& i: items) {
					if(i->getToken() == e.first) {
						item = i;
					}
				}
				break;
			}
		}
	}

	if(item) {
		item->setData(*entry);
		// The address may have changed what the favorite is connected to.
		item->setConnectState(computeConnectState(*item, server->getHubService().getHubs()));
		fire(FavoriteHubServiceListener::Updated(), item, false);
		server->getHubService().favoriteChanged(item->getData()->keys);
	}
}

void FavoriteHubService::apply(FavoriteHubEntry& entry, const FavoriteHubUpdate& u) {
	if(u.name) entry.setName(*u.name);
	if(u.server) entry.setServer(*u.server);
	if(u.description) entry.setHubDescription(*u.description);
	if(u.password) entry.setPassword(*u.password);
	if(u.nick) entry.get(HubSettings::Nick) = *u.nick;
	if(u.userDescription) entry.get(HubSettings::Description) = *u.userDescription;
	if(u.encoding) entry.setEncoding(*u.encoding);
	if(u.ip4) entry.get(HubSettings::UserIp) = *u.ip4;
	if(u.ip6) entry.get(HubSettings::UserIp6) = *u.ip6;
	if(u.connectionMode4) entry.get(HubSettings::Connection) = *u.connectionMode4;
	if(u.connectionMode6) entry.get(HubSettings::Connection6) = *u.connectionMode6;
	if(u.showJoins) entry.get(HubSettings::ShowJoins) = *u.showJoins;
	if(u.favShowJoins) entry.get(HubSettings::FavShowJoins) = *u.favShowJoins;
	if(u.logMain) entry.get(HubSettings::LogMainChat) = *u.logMain;
}

FavoriteHubItem::Ptr FavoriteHubService::add(const FavoriteHubUpdate& update) {
	if(!update.name || update.name->empty()) {
		JsonUtil::throwError("name", JsonException::ERROR_MISSING, "Field is missing");
	}
	if(!update.server || update.server->empty()) {
		JsonUtil::throwError("hub_url", JsonException::ERROR_MISSING, "Field is missing");
	}

	auto fm = FavoriteManager::getInstance();
	if(!fm || !running) {
		throw std::runtime_error("The favorite hubs aren't available");
	}

	if(fm->getFavoriteHubEntry(*update.server)) {
		JsonUtil::throwError("hub_url", JsonException::ERROR_EXISTS, "This hub is already in the favorites");
	}

	FavoriteHubEntry entry;
	apply(entry, update);
	// The manager tells us about the new entry (and so makes the item) before this returns.
	fm->addFavorite(entry);

	auto stored = fm->getFavoriteHubEntry(*update.server);
	uint32_t id = 0;
	if(stored) {
		std::lock_guard<std::mutex> l(mutex);
		for(const auto& e: entries) {
			if(e.second == stored) {
				id = e.first;
			}
		}
	}

	auto item = id ? find(id) : nullptr;
	if(!item) {
		throw std::runtime_error("The favorite hub could not be added");
	}
	return item;
}

FavoriteHubItem::Ptr FavoriteHubService::edit(uint32_t id, const FavoriteHubUpdate& update) {
	auto fm = FavoriteManager::getInstance();
	auto entry = findEntry(id);
	auto item = find(id);
	if(!fm || !entry || !item) {
		throw RequestException(status::not_found, "Favorite hub " + std::to_string(id) + " was not found");
	}

	if(update.server) {
		if(update.server->empty()) {
			JsonUtil::throwError("hub_url", JsonException::ERROR_INVALID, "Field can't be empty");
		}

		// Another favorite having the address is a clash; this one having it is not.
		auto other = fm->getFavoriteHubEntry(*update.server);
		if(other && other != entry) {
			JsonUtil::throwError("hub_url", JsonException::ERROR_EXISTS, "This hub is already in the favorites");
		}
	}

	if(update.name && update.name->empty()) {
		JsonUtil::throwError("name", JsonException::ERROR_INVALID, "Field can't be empty");
	}

	// Tells us about the change (and so refreshes the item) before it returns.
	fm->editFavorite(entry, [&](FavoriteHubEntry& e) { apply(e, update); });
	return item;
}

bool FavoriteHubService::remove(uint32_t id) {
	auto fm = FavoriteManager::getInstance();
	auto entry = findEntry(id);
	if(!fm || !entry) {
		return false;
	}

	fm->removeFavorite(entry);
	return true;
}

}
}
