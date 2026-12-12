/*
 * Copyright (C) 2001-2025 Jacek Sieka, arnetheduck on gmail point com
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

#ifndef DCPLUSPLUS_DCPP_FAVHUBGROUP_H
#define DCPLUSPLUS_DCPP_FAVHUBGROUP_H

#include <unordered_map>

#include <dcpp/settings/HubSettings.h>

namespace dcpp {

/** A favorite hub group: settings for its hubs that they don't set themselves, and the share
profile of those that have none of their own. */
struct FavHubGroupSettings : HubSettings, ShareProfileSettings {
	FavHubGroupSettings() { }
	FavHubGroupSettings(const HubSettings& settings) : HubSettings(settings) { }
};

typedef std::unordered_map<string, FavHubGroupSettings> FavHubGroups;
typedef FavHubGroups::value_type FavHubGroup;

} // namespace dcpp

#endif
