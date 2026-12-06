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

#ifndef DCPLUSPLUS_DCPP_WEB_SYSTEM_API_H
#define DCPLUSPLUS_DCPP_WEB_SYSTEM_API_H

#include <dcpp/web/api/ApiModule.h>

namespace dcpp {
namespace web {

/** "system": information about the client, the away state, and restarting the web server or the client. */
class SystemApi : public SubscribableApiModule {
public:
	explicit SystemApi(Session* session);

	/** What the login response and system/system_info tell a client about this installation. */
	static json getSystemInfo();
	static json serializeAwayState();

private:
	int handleGetStats(ApiRequest& request);
	int handleGetAwayState(ApiRequest& request);
	int handleSetAway(ApiRequest& request);
	int handleRestartWeb(ApiRequest& request);
	int handleShutdown(ApiRequest& request);
	int handleGetSystemInfo(ApiRequest& request);
};

}
}

#endif
