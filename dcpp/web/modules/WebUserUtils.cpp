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
#include <dcpp/web/modules/WebUserUtils.h>

#include <dcpp/web/api/WebUser.h>

namespace dcpp {
namespace web {

const PropertyList WebUserUtils::properties = {
	{ PROP_NAME, "username", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_PERMISSIONS, "permissions", TYPE_LIST_NUMERIC, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_ACTIVE_SESSIONS, "active_sessions", TYPE_NUMERIC_OTHER, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_LAST_LOGIN, "last_login", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
};

const PropertyItemHandler<WebUserPtr> WebUserUtils::propertyHandler = {
	properties,
	WebUserUtils::getStringInfo, WebUserUtils::getNumericInfo, WebUserUtils::compareItems,
	WebUserUtils::serializeItem, WebUserUtils::filterItem
};

json WebUserUtils::serializeItem(const WebUserPtr& user, int property) {
	if(property == PROP_PERMISSIONS) {
		return WebUser::permissionsToStringList(user->getPermissions());
	}

	return json();
}

bool WebUserUtils::filterItem(const WebUserPtr& user, int property, const StringMatch& textMatcher, double) {
	if(property == PROP_PERMISSIONS) {
		const auto access = stringToAccess(textMatcher.pattern);
		if(access != Access::LAST) {
			return user->hasPermission(access);
		}
	}

	return false;
}

int WebUserUtils::compareItems(const WebUserPtr& a, const WebUserPtr& b, int property) {
	if(property == PROP_PERMISSIONS) {
		if(a->isAdmin() != b->isAdmin()) {
			return a->isAdmin() ? 1 : -1;
		}

		return a->countPermissions() < b->countPermissions() ? -1 : (a->countPermissions() > b->countPermissions() ? 1 : 0);
	}

	return 0;
}

std::string WebUserUtils::getStringInfo(const WebUserPtr& user, int property) {
	return property == PROP_NAME ? user->getUserName() : std::string();
}

double WebUserUtils::getNumericInfo(const WebUserPtr& user, int property) {
	switch(property) {
	case PROP_LAST_LOGIN: return static_cast<double>(user->getLastLogin());
	case PROP_ACTIVE_SESSIONS: return static_cast<double>(user->getActiveSessions());
	default: return 0;
	}
}

}
}
