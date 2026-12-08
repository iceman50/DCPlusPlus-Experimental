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

#ifndef DCPLUSPLUS_DCPP_WEB_CORE_SETTINGS_H
#define DCPLUSPLUS_DCPP_WEB_CORE_SETTINGS_H

#include <dcpp/web/api/ApiSettingItem.h>

#include <string>

namespace dcpp {
namespace web {

/**
 * The client's own settings under the keys of the web API (nick, upload_slots, tcp_port...).
 * Most keys are one of this client's settings. Some are settings this client doesn't have; their items
 * exist so a settings page can still be shown, but the value isn't used by anything.
 *
 * The settings belong to the part of the client that runs on the core thread: the values must be read and
 * written there (see WebServerManager::runOnCore).
 */
namespace CoreSettings {

/** What changing a setting needs done afterwards (flags). */
enum Effect : unsigned {
	EFFECT_NONE = 0,
	/** Listening ports, incoming mode, bind address: the connectivity is set up again. */
	EFFECT_CONNECTIVITY = 1,
	/** The proxy settings: the sockets are told. */
	EFFECT_PROXY = 2,
	/** What is shared: the share is refreshed. */
	EFFECT_SHARE = 4
};

/** The item for the key, or null. */
ApiSettingItem* find(const std::string& key);

/** Whether the item is one of the client's (and so needs the core thread) and not one of the web server's. */
bool isCore(const ApiSettingItem& item);

/** What changing the item needs done afterwards (Effect flags). */
unsigned getEffect(const ApiSettingItem& item);

/** Save the client's settings. Core thread. */
void save();

}

}
}

#endif
