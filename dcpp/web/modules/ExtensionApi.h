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
#ifndef DCPLUSPLUS_DCPP_WEB_EXTENSION_API_H
#define DCPLUSPLUS_DCPP_WEB_EXTENSION_API_H

#include <dcpp/web/api/ApiModule.h>

namespace dcpp {
namespace web {

/**
 * "extensions": the extensions of AirDC++ run as scripts inside the client, which this client doesn't have.
 * The module is here so clients that look at it find an empty list; installing one is refused. (Programs
 * that connect from outside use the hooks and the other modules without being registered as extensions.)
 */
class ExtensionApi : public SubscribableApiModule {
public:
	explicit ExtensionApi(Session* session);

private:
	int handleGetExtensions(ApiRequest& request);
	int handleGetEngineStatuses(ApiRequest& request);
	int handleGetExtension(ApiRequest& request);
	int handleInstall(ApiRequest& request);
};

}
}

#endif
