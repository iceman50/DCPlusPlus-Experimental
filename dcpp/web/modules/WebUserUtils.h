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

#ifndef DCPLUSPLUS_DCPP_WEB_WEB_USER_UTILS_H
#define DCPLUSPLUS_DCPP_WEB_WEB_USER_UTILS_H

#include <dcpp/web/api/Forward.h>
#include <dcpp/web/api/Property.h>

namespace dcpp {
namespace web {

/** How a web user looks in a list view (the "web_user_view" of the web_users module). */
class WebUserUtils {
public:
	static const PropertyList properties;
	static const PropertyItemHandler<WebUserPtr> propertyHandler;

	enum Properties {
		PROP_NAME,
		PROP_PERMISSIONS,
		PROP_ACTIVE_SESSIONS,
		PROP_LAST_LOGIN,
		PROP_LAST
	};

	static json serializeItem(const WebUserPtr& user, int property);
	static bool filterItem(const WebUserPtr& user, int property, const StringMatch& textMatcher, double numericMatcher);
	static int compareItems(const WebUserPtr& a, const WebUserPtr& b, int property);
	static std::string getStringInfo(const WebUserPtr& user, int property);
	static double getNumericInfo(const WebUserPtr& user, int property);
};

}
}

#endif
