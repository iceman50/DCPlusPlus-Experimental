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
#include <dcpp/web/modules/Modules.h>

#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/modules/ConnectivityApi.h>
#include <dcpp/web/modules/EventApi.h>
#include <dcpp/web/modules/ExtensionApi.h>
#include <dcpp/web/modules/FavoriteDirectoryApi.h>
#include <dcpp/web/modules/FilelistApi.h>
#include <dcpp/web/modules/FilesystemApi.h>
#include <dcpp/web/modules/HashApi.h>
#include <dcpp/web/modules/FavoriteHubApi.h>
#include <dcpp/web/modules/HistoryApi.h>
#include <dcpp/web/modules/HubApi.h>
#include <dcpp/web/modules/MenuApi.h>
#include <dcpp/web/modules/PrivateChatApi.h>
#include <dcpp/web/modules/QueueApi.h>
#include <dcpp/web/modules/SearchApi.h>
#include <dcpp/web/modules/SessionApi.h>
#include <dcpp/web/modules/SettingApi.h>
#include <dcpp/web/modules/ShareApi.h>
#include <dcpp/web/modules/ShareProfileApi.h>
#include <dcpp/web/modules/ShareRootApi.h>
#include <dcpp/web/modules/SystemApi.h>
#include <dcpp/web/modules/TransferApi.h>
#include <dcpp/web/modules/UserApi.h>
#include <dcpp/web/modules/ViewFileApi.h>
#include <dcpp/web/modules/WebUserApi.h>

namespace dcpp {
namespace web {

namespace {

template<class T>
void add(WebServerManager& manager, const char* name) {
	manager.registerModule(name, [](Session* s) { return std::unique_ptr<ApiModule>(new T(s)); });
}

}

void registerModules(WebServerManager& manager) {
	add<ConnectivityApi>(manager, "connectivity");
	add<EventApi>(manager, "events");
	add<ExtensionApi>(manager, "extensions");
	add<FavoriteDirectoryApi>(manager, "favorite_directories");
	add<FavoriteHubApi>(manager, "favorite_hubs");
	add<FilelistApi>(manager, "filelists");
	add<FilesystemApi>(manager, "filesystem");
	add<HashApi>(manager, "hash");
	add<HistoryApi>(manager, "histories");
	add<HubApi>(manager, "hubs");
	add<MenuApi>(manager, "menus");
	add<PrivateChatApi>(manager, "private_chat");
	add<QueueApi>(manager, "queue");
	add<SearchApi>(manager, "search");
	add<SessionApi>(manager, "sessions");
	add<SettingApi>(manager, "settings");
	add<ShareApi>(manager, "share");
	add<ShareProfileApi>(manager, "share_profiles");
	add<ShareRootApi>(manager, "share_roots");
	add<SystemApi>(manager, "system");
	add<TransferApi>(manager, "transfers");
	add<UserApi>(manager, "users");
	add<ViewFileApi>(manager, "view_files");
	add<WebUserApi>(manager, "web_users");
}

}
}
