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

#ifndef DCPLUSPLUS_DCPP_WEB_FORWARD_H
#define DCPLUSPLUS_DCPP_WEB_FORWARD_H

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

class ApiModule;
class ApiRequest;
class Session;
class WebServerManager;
class Timer;
class WebSocketConnection;
class WebUser;
class WebUserManager;

typedef std::shared_ptr<Session> SessionPtr;
typedef std::shared_ptr<WebUser> WebUserPtr;
typedef std::vector<SessionPtr> SessionList;
typedef std::vector<WebUserPtr> WebUserList;
typedef std::vector<std::string> StringList;

/** Identifies a session within this process (the "session_id" the API reports). Never 0. */
typedef uint32_t LocalSessionId;

}
}

#endif
