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

#ifndef DCPLUSPLUS_DCPP_WEB_HUB_USER_H
#define DCPLUSPLUS_DCPP_WEB_HUB_USER_H

#include <dcpp/forward.h>
#include <dcpp/web/api/Json.h>
#include <dcpp/web/api/Property.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

/** The name and address of a hub, shared by the hub's users so they all show its current name. */
class HubLabel {
public:
	HubLabel(uint32_t id, const std::string& url) : id(id), url(url) { }

	uint32_t getId() const noexcept { return id; }
	const std::string& getUrl() const noexcept { return url; }
	std::string getName() const;
	void setName(const std::string& name);

private:
	const uint32_t id;
	const std::string url;
	mutable std::mutex mutex;
	std::string name;
};

/**
 * A user in a hub as the API shows it. The core's OnlineUser objects can only be used while the hub calls
 * us about them, so this keeps a copy of what the API needs. The copy is replaced as a whole when the user
 * changes, so a reader always sees a consistent set of values.
 */
class HubUser {
public:
	typedef std::shared_ptr<HubUser> Ptr;

	struct Data {
		std::string cid;
		std::string nick;
		std::string description;
		std::string tag;
		std::string email;
		std::string ip4, ip6;
		std::string country4, country6;
		/** The client program and its version. */
		std::string application;
		int64_t shareSize = 0;
		int64_t uploadSpeed = 0;
		int64_t downloadSpeed = 0;
		int64_t fileCount = 0;
		int slots = 0;
		std::vector<std::string> supports;
		std::set<std::string> flags;
		bool op = false;
		bool favorite = false;
		/** The hub's own entry in its user list. */
		bool hub = false;
		bool bot = false;
		bool ignored = false;
		bool self = false;
	};

	typedef std::shared_ptr<const Data> DataPtr;

	/** Copy what the API needs of the user. Call it while the hub's callback that gave the user is running. */
	HubUser(const OnlineUser& user, const std::shared_ptr<HubLabel>& hub);

	/** The id of the user in the API. (Not the hub's session id: NMDC hubs have none.) */
	uint32_t getToken() const noexcept { return token; }
	const std::shared_ptr<HubLabel>& getHub() const noexcept { return hub; }
	DataPtr getData() const;

	/** Read the user again; returns the ids (HubUserUtils::Properties) of the properties that changed. */
	PropertyIdSet update(const OnlineUser& user);

	/** The user as the hub's user list and chat messages show it. */
	json serialize() const;

	static Data readData(const OnlineUser& user);

private:
	const uint32_t token;
	const std::shared_ptr<HubLabel> hub;
	DataPtr data;
};

typedef std::shared_ptr<HubUser> HubUserPtr;
typedef std::vector<HubUserPtr> HubUserList;

/** The properties of hub users in the "hub_user_view". */
class HubUserUtils {
public:
	static const PropertyList properties;
	static const PropertyItemHandler<HubUserPtr> propertyHandler;

	enum Properties {
		PROP_NICK,
		PROP_SHARED,
		PROP_DESCRIPTION,
		PROP_TAG,
		PROP_UPLOAD_SPEED,
		PROP_DOWNLOAD_SPEED,
		PROP_IP4,
		PROP_IP6,
		PROP_EMAIL,
		PROP_FILES,
		PROP_HUB_ID,
		PROP_HUB_URL,
		PROP_HUB_NAME,
		PROP_SUPPORTS,
		PROP_FLAGS,
		PROP_CID,
		PROP_UPLOAD_SLOTS,
		PROP_LAST
	};

	static json serializeProperty(const HubUserPtr& user, int property);
	static bool filterProperty(const HubUserPtr& user, int property, const StringMatch& textMatcher, double numericMatcher);
	static int compareUsers(const HubUserPtr& a, const HubUserPtr& b, int property);
	static std::string getStringInfo(const HubUserPtr& user, int property);
	static double getNumericInfo(const HubUserPtr& user, int property);

	static json serializeIp(const std::string& ip, const std::string& country);
};

}
}

#endif
