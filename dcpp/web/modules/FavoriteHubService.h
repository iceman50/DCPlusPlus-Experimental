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

#ifndef DCPLUSPLUS_DCPP_WEB_FAVORITE_HUB_SERVICE_H
#define DCPLUSPLUS_DCPP_WEB_FAVORITE_HUB_SERVICE_H

#include <dcpp/core/Speaker.h>
#include <dcpp/core/classes/tribool.h>
#include <dcpp/favorites/FavoriteManagerListener.h>
#include <dcpp/forward.h>
#include <dcpp/web/modules/HubService.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

class WebServerManager;

/**
 * A favorite hub as the API shows it. The favorites belong to the part of the client that runs on the
 * core thread and have no ids, so the API keeps a copy of what it shows and gives each favorite an id.
 * The copy is replaced as a whole when the favorite changes.
 */
class FavoriteHubItem {
public:
	typedef std::shared_ptr<FavoriteHubItem> Ptr;

	struct Data {
		std::string name;
		std::string server;
		std::string description;
		bool hasPassword = false;
		std::string nick;
		std::string userDescription;
		std::string encoding;
		std::string ip4, ip6;
		int connectionMode4 = 0;
		int connectionMode6 = 0;
		tribool showJoins = indeterminate;
		tribool favShowJoins = indeterminate;
		tribool logMain = indeterminate;
		bool hasShareProfile = false;
		/** The canonical forms (Util::hubUrlKey) of the address and the failover addresses. */
		std::vector<std::string> keys;
	};
	typedef std::shared_ptr<const Data> DataPtr;

	/** A state in the API's numbers: 0 disconnected, 1 connecting, 2 connected. */
	struct ConnectState {
		int state = 0;
		/** The API id of the hub that is up (0 for none). */
		uint32_t hubId = 0;
	};

	FavoriteHubItem(uint32_t id, const FavoriteHubEntry& entry);

	uint32_t getToken() const noexcept { return id; }
	DataPtr getData() const;
	ConnectState getConnectState() const;

	void setData(const FavoriteHubEntry& entry);
	/** @return whether it changed */
	bool setConnectState(const ConnectState& state);

	static Data readData(const FavoriteHubEntry& entry);

private:
	const uint32_t id;
	mutable std::mutex mutex;
	DataPtr data;
	ConnectState connectState;
};

class FavoriteHubServiceListener {
public:
	virtual ~FavoriteHubServiceListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> Added;
	typedef X<1> Removed;
	/** The bool tells that only the connection state changed. */
	typedef X<2> Updated;

	virtual void on(Added, const FavoriteHubItem::Ptr&) noexcept { }
	virtual void on(Removed, const FavoriteHubItem::Ptr&) noexcept { }
	virtual void on(Updated, const FavoriteHubItem::Ptr&, bool) noexcept { }
};

/** What a request changes of a favorite hub: what isn't set stays. */
struct FavoriteHubUpdate {
	std::optional<std::string> name;
	std::optional<std::string> server;
	std::optional<std::string> description;
	std::optional<std::string> password;
	std::optional<std::string> nick;
	std::optional<std::string> userDescription;
	std::optional<std::string> encoding;
	std::optional<std::string> ip4, ip6;
	/** HubSettings::getMinInt() for "use the global setting" */
	std::optional<int> connectionMode4, connectionMode6;
	std::optional<tribool> showJoins, favShowJoins, logMain;
};

/**
 * Follows the favorite hubs for the web API and changes them. Changes (and the first read) must happen
 * where the windows work with the favorites; see WebServerManager::runOnCore.
 */
class FavoriteHubService : public Speaker<FavoriteHubServiceListener>, private FavoriteManagerListener, private HubServiceListener {
public:
	explicit FavoriteHubService(WebServerManager* server);
	~FavoriteHubService();

	/** Read the favorites and follow them. Needs the favorites to exist (it does nothing without them). */
	void start();
	void stop();

	/** In the order of the favorites list. */
	std::vector<FavoriteHubItem::Ptr> getItems() const;
	FavoriteHubItem::Ptr find(uint32_t id) const;
	/** The id of the favorite that has the address (or a failover address), or 0. */
	uint32_t findIdByUrl(const std::string& url) const;

	// ---- Changes, on the core thread ----

	/** @throws JsonException for a missing address or name, or an address that is in use */
	FavoriteHubItem::Ptr add(const FavoriteHubUpdate& update);
	/** @throws JsonException for an address that is in use, RequestException (404) when there is no such favorite */
	FavoriteHubItem::Ptr edit(uint32_t id, const FavoriteHubUpdate& update);
	/** False when there is no such favorite. */
	bool remove(uint32_t id);

private:
	// FavoriteManagerListener
	void on(FavoriteManagerListener::FavoriteAdded, const FavoriteHubEntryPtr entry) noexcept override;
	void on(FavoriteManagerListener::FavoriteRemoved, const FavoriteHubEntryPtr entry) noexcept override;
	void on(FavoriteManagerListener::FavoriteUpdated, const FavoriteHubEntryPtr entry) noexcept override;

	// HubServiceListener
	void on(HubServiceListener::HubCreated, const HubEntry::Ptr&) noexcept override { updateConnectStates(); }
	void on(HubServiceListener::HubRemoved, const HubEntry::Ptr&) noexcept override { updateConnectStates(); }
	void on(HubServiceListener::HubUpdated, const HubEntry::Ptr&, const std::set<std::string>& fields) noexcept override;

	FavoriteHubItem::Ptr addItem(const FavoriteHubEntryPtr entry);
	FavoriteHubEntryPtr findEntry(uint32_t id) const;
	FavoriteHubItem::ConnectState computeConnectState(const FavoriteHubItem& item, const std::vector<HubEntry::Ptr>& hubs) const;
	void updateConnectStates();
	static void apply(FavoriteHubEntry& entry, const FavoriteHubUpdate& update);

	WebServerManager* const server;
	std::atomic<bool> running { false };
	std::atomic<uint32_t> nextId { 1 };

	mutable std::mutex mutex;
	std::vector<FavoriteHubItem::Ptr> items;
	// The core's entry of each item; only valid on the core thread, and only while the item exists.
	std::map<uint32_t, FavoriteHubEntryPtr> entries;
};

}
}

#endif
