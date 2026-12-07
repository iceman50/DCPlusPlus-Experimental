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
#include <dcpp/web/modules/ConnectivityApi.h>

#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/search/SearchManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/api/CoreCall.h>

namespace dcpp {
namespace web {

namespace {

std::string modeText(int mode) {
	switch(mode) {
	case SettingsManager::INCOMING_ACTIVE: return "Active mode (direct connection)";
	case SettingsManager::INCOMING_ACTIVE_UPNP: return "Active mode (port mapping)";
	case SettingsManager::INCOMING_PASSIVE: return "Passive mode";
	case SettingsManager::INCOMING_DISABLED: return "Disabled";
	default: return "Invalid configuration";
	}
}

}

ConnectivityApi::ConnectivityApi(Session* s) : SubscribableApiModule(s, Access::SETTINGS_VIEW), nextMessageId(1) {
	createSubscriptions({ "connectivity_detection_message", "connectivity_detection_started", "connectivity_detection_finished" });

	handler(Access::SETTINGS_VIEW, METHOD_GET, { Param::exact("status") }, &ConnectivityApi::handleGetStatus);
	handler(Access::SETTINGS_EDIT, METHOD_POST, { Param::exact("detect") }, &ConnectivityApi::handleDetect);

	ConnectivityManager::getInstance()->addListener(this);
}

ConnectivityApi::~ConnectivityApi() {
	ConnectivityManager::getInstance()->removeListener(this);
}

json ConnectivityApi::serializeStatus(bool v6) {
	auto cm = ConnectivityManager::getInstance();
	const auto mode = cm->get(v6 ? SettingsManager::INCOMING_CONNECTIONS6 : SettingsManager::INCOMING_CONNECTIONS);
	const bool enabled = mode != SettingsManager::INCOMING_DISABLED;
	// This client has a single detection switch for both address families.
	const bool autoDetect = enabled && cm->get(SettingsManager::AUTO_DETECT_CONNECTION);

	auto field = [](const std::string& s) { return s.empty() ? std::string("undefined") : s; };
	return {
		{ "auto_detect", autoDetect },
		{ "enabled", enabled },
		{ "text", autoDetect ? cm->getStatus(v6) : modeText(mode) },
		{ "bind_address", field(cm->get(v6 ? SettingsManager::BIND_ADDRESS6 : SettingsManager::BIND_ADDRESS)) },
		{ "external_ip", field(cm->get(v6 ? SettingsManager::EXTERNAL_IP6 : SettingsManager::EXTERNAL_IP)) }
	};
}

int ConnectivityApi::handleGetStatus(ApiRequest& request) {
	auto connections = ConnectionManager::getInstance();
	auto searches = SearchManager::getInstance();
	request.setResponseBody({
		{ "status_v4", serializeStatus(false) },
		{ "status_v6", serializeStatus(true) },
		{ "tcp_port", connections ? Util::toInt(connections->getPort()) : 0 },
		{ "tls_port", connections ? Util::toInt(connections->getSecurePort()) : 0 },
		{ "udp_port", searches ? Util::toInt(searches->getPort()) : 0 }
	});
	return status::ok;
}

int ConnectivityApi::handleDetect(ApiRequest& request) {
	return answerFromCore(request, [] {
		ConnectivityManager::getInstance()->detectConnection();
		return json();
	});
}

void ConnectivityApi::on(ConnectivityManagerListener::Message, const std::string& message) noexcept {
	if(!subscriptionActive("connectivity_detection_message")) {
		return;
	}

	const json data = {
		{ "id", nextMessageId++ },
		{ "text", message },
		{ "time", GET_TIME() },
		{ "severity", "info" },
		{ "label", "" },
		{ "is_read", true },
		{ "highlights", json::array() },
		{ "type", "log" }
	};
	addAsyncTask([this, data] { maybeSend("connectivity_detection_message", [&] { return data; }); });
}

void ConnectivityApi::on(ConnectivityManagerListener::Started) noexcept {
	if(!subscriptionActive("connectivity_detection_started")) {
		return;
	}

	addAsyncTask([this] { maybeSend("connectivity_detection_started", [] { return json({ { "v6", false } }); }); });
}

void ConnectivityApi::on(ConnectivityManagerListener::Finished) noexcept {
	if(!subscriptionActive("connectivity_detection_finished")) {
		return;
	}

	// The detection doesn't report whether it failed.
	addAsyncTask([this] { maybeSend("connectivity_detection_finished", [] { return json({ { "v6", false }, { "failed", false } }); }); });
}

}
}
