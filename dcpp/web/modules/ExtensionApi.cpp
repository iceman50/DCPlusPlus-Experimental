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
#include <dcpp/web/modules/ExtensionApi.h>

#include <dcpp/web/api/Json.h>

namespace dcpp {
namespace web {

ExtensionApi::ExtensionApi(Session* s) : SubscribableApiModule(s, Access::SETTINGS_VIEW) {
	createSubscriptions({ "extension_added", "extension_removed", "extension_installation_started",
		"extension_installation_succeeded", "extension_installation_failed" });

	handler(Access::SETTINGS_VIEW, METHOD_GET, {}, &ExtensionApi::handleGetExtensions);
	handler(Access::ADMIN, METHOD_POST, {}, &ExtensionApi::handleInstall);
	handler(Access::ADMIN, METHOD_POST, { Param::exact("download") }, &ExtensionApi::handleInstall);
	handler(Access::SETTINGS_VIEW, METHOD_GET, { Param::exact("engines"), Param::exact("status") }, &ExtensionApi::handleGetEngineStatuses);
	handler(Access::SETTINGS_VIEW, METHOD_GET, { Param::any("extension") }, &ExtensionApi::handleGetExtension);
}

int ExtensionApi::handleGetExtensions(ApiRequest& request) {
	request.setResponseBody(json::array());
	return status::ok;
}

int ExtensionApi::handleGetEngineStatuses(ApiRequest& request) {
	request.setResponseBody(json::array());
	return status::ok;
}

int ExtensionApi::handleGetExtension(ApiRequest& request) {
	request.setResponseErrorStr("Extension " + request.getStringParam("extension") + " was not found");
	return status::not_found;
}

int ExtensionApi::handleInstall(ApiRequest& request) {
	request.setResponseErrorStr("Extensions can't be installed: this client doesn't run extensions");
	return status::not_implemented;
}

}
}
