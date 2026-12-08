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

#ifndef DCPLUSPLUS_DCPP_WEB_FAVORITE_HUB_API_H
#define DCPLUSPLUS_DCPP_WEB_FAVORITE_HUB_API_H

#include <dcpp/web/api/AsyncStrand.h>
#include <dcpp/web/api/ListViewController.h>
#include <dcpp/web/modules/FavoriteHubService.h>

namespace dcpp {
namespace web {

/** The properties of favorite hubs in the "favorite_hub_view". */
class FavoriteHubUtils {
public:
	static const PropertyList properties;
	static const PropertyItemHandler<FavoriteHubItem::Ptr> propertyHandler;

	enum Properties {
		PROP_NAME,
		PROP_HUB_URL,
		PROP_HUB_DESCRIPTION,
		PROP_AUTO_CONNECT,
		PROP_SHARE_PROFILE,
		PROP_CONNECT_STATE,
		PROP_NICK,
		PROP_HAS_PASSWORD,
		PROP_USER_DESCRIPTION,
		PROP_NMDC_ENCODING,
		PROP_AWAY_MESSAGE,
		PROP_CONN_MODE4,
		PROP_CONN_MODE6,
		PROP_IP4,
		PROP_IP6,
		PROP_SHOW_JOINS,
		PROP_FAV_SHOW_JOINS,
		PROP_CHAT_NOTIFY,
		PROP_LOG_HUB_CHAT,
		PROP_LAST
	};

	static json serializeProperty(const FavoriteHubItem::Ptr& item, int property);
	static std::string getStringInfo(const FavoriteHubItem::Ptr& item, int property);
	static double getNumericInfo(const FavoriteHubItem::Ptr& item, int property);
	static int compareItems(const FavoriteHubItem::Ptr& a, const FavoriteHubItem::Ptr& b, int property);
	static bool filterItem(const FavoriteHubItem::Ptr& item, int property, const StringMatch& textMatcher, double numericMatcher);
};

/** "favorite_hubs": the hubs saved in the favorites. */
class FavoriteHubApi : public SubscribableApiModule, private FavoriteHubServiceListener {
public:
	explicit FavoriteHubApi(Session* session);
	~FavoriteHubApi() override;

	static json serialize(const FavoriteHubItem::Ptr& item);

private:
	int handleGetHubs(ApiRequest& request);
	int handleGetHub(ApiRequest& request);
	int handleAddHub(ApiRequest& request);
	int handleUpdateHub(ApiRequest& request);
	int handleRemoveHub(ApiRequest& request);

	FavoriteHubService& getService() const noexcept;
	static FavoriteHubUpdate readUpdate(const json& body);

	void on(FavoriteHubServiceListener::Added, const FavoriteHubItem::Ptr& item) noexcept override;
	void on(FavoriteHubServiceListener::Removed, const FavoriteHubItem::Ptr& item) noexcept override;
	void on(FavoriteHubServiceListener::Updated, const FavoriteHubItem::Ptr& item, bool connectStateOnly) noexcept override;

	AsyncStrand strand;
	ListViewController<FavoriteHubItem::Ptr> view;
};

}
}

#endif
