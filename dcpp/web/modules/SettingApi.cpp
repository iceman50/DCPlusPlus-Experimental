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
#include <dcpp/web/modules/SettingApi.h>

#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/SettingUtils.h>
#include <dcpp/web/api/WebUser.h>

namespace dcpp {
namespace web {

namespace {

std::mutex finderMutex;
SettingApi::CoreSettingFinder coreFinder;
SettingApi::CoreSettingsChanged coreChanged;

}

void SettingApi::setCoreSettingFinder(CoreSettingFinder f) {
	std::lock_guard<std::mutex> l(finderMutex);
	coreFinder = std::move(f);
}

void SettingApi::setCoreSettingsChanged(CoreSettingsChanged f) {
	std::lock_guard<std::mutex> l(finderMutex);
	coreChanged = std::move(f);
}

SettingApi::SettingApi(Session* s) : ApiModule(s) {
	handler(Access::SETTINGS_VIEW, METHOD_POST, { Param::exact("definitions") }, &SettingApi::handleGetDefinitions);
	handler(Access::ANY, METHOD_POST, { Param::exact("get") }, &SettingApi::handleGetValues);
	handler(Access::SETTINGS_EDIT, METHOD_POST, { Param::exact("set") }, &SettingApi::handleSetValues);
	handler(Access::SETTINGS_EDIT, METHOD_POST, { Param::exact("reset") }, &SettingApi::handleResetValues);
	handler(Access::ANY, METHOD_POST, { Param::exact("get_defaults") }, &SettingApi::handleGetDefaults);
	handler(Access::SETTINGS_EDIT, METHOD_POST, { Param::exact("set_defaults") }, &SettingApi::handleSetDefaults);
}

ApiSettingItem* SettingApi::findItem(const std::string& key) {
	CoreSettingFinder finder;
	{
		std::lock_guard<std::mutex> l(finderMutex);
		finder = coreFinder;
	}

	if(finder) {
		if(auto* item = finder(key)) {
			return item;
		}
	}

	return session->getServer()->getSettings().find(key);
}

std::vector<ApiSettingItem*> SettingApi::parseKeys(const json& body) {
	std::vector<ApiSettingItem*> ret;
	const auto keys = JsonUtil::getField<std::vector<std::string>>("keys", body, true);
	for(const auto& key: keys) {
		auto* item = findItem(key);
		if(!item) {
			JsonUtil::throwError(key, JsonException::ERROR_INVALID, "Setting not found");
		}
		ret.push_back(item);
	}
	return ret;
}

int SettingApi::handleGetDefinitions(ApiRequest& request) {
	auto ret = json::array();
	for(auto* item: parseKeys(request.getRequestBody())) {
		ret.push_back(SettingUtils::serializeDefinition(*item));
	}
	request.setResponseBody(ret);
	return status::ok;
}

int SettingApi::handleGetDefaults(ApiRequest& request) {
	auto ret = json::object();
	for(auto* item: parseKeys(request.getRequestBody())) {
		ret[item->name] = item->getDefaultValue();
	}
	request.setResponseBody(ret);
	return status::ok;
}

int SettingApi::handleGetValues(ApiRequest& request) {
	const auto& body = request.getRequestBody();

	auto mode = JsonUtil::getEnumFieldDefault("value_mode", body, "current", { "current", "force_auto", "force_manual" });
	if(JsonUtil::getOptionalFieldDefault<bool>("force_auto_values", body, false)) {
		mode = "force_auto";
	}

	auto ret = json::object();
	for(auto* item: parseKeys(body)) {
		if(mode != "force_manual" && item->usingAutoValue(mode == "force_auto")) {
			ret[item->name] = item->getAutoValue();
		} else {
			ret[item->name] = item->getValue();
		}
	}

	request.setResponseBody(ret);
	return status::ok;
}

int SettingApi::handleSetValues(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	if(!body.is_object()) {
		JsonUtil::throwError("settings", JsonException::ERROR_INVALID, "The request must be an object of keys and values");
	}

	// Everything is checked before anything is changed.
	std::vector<std::pair<ApiSettingItem*, json>> changes;
	for(const auto& e: body.items()) {
		auto* item = findItem(e.key());
		if(!item) {
			JsonUtil::throwError(e.key(), JsonException::ERROR_INVALID, "Setting not found");
		}
		changes.emplace_back(item, SettingUtils::validateValue(e.value(), *item));
	}

	auto& settings = session->getServer()->getSettings();
	bool core = false;
	for(auto& c: changes) {
		auto* webItem = settings.find(c.first->name);
		if(webItem == c.first) {
			settings.setValue(*c.first, c.second);
		} else {
			c.first->setValue(c.second);
			core = true;
		}
	}

	settings.save();

	if(core) {
		CoreSettingsChanged changed;
		{
			std::lock_guard<std::mutex> l(finderMutex);
			changed = coreChanged;
		}
		if(changed) {
			// Applying may take a while (reconnecting, restarting listeners); the request doesn't wait for it.
			addAsyncTask(changed);
		}
	}

	return status::no_content;
}

int SettingApi::handleResetValues(ApiRequest& request) {
	auto& settings = session->getServer()->getSettings();
	bool core = false;
	for(auto* item: parseKeys(request.getRequestBody())) {
		if(settings.find(item->name) == item) {
			settings.unset(*item);
		} else {
			item->unset();
			core = true;
		}
	}

	settings.save();

	if(core) {
		CoreSettingsChanged changed;
		{
			std::lock_guard<std::mutex> l(finderMutex);
			changed = coreChanged;
		}
		if(changed) {
			addAsyncTask(changed);
		}
	}

	return status::no_content;
}

int SettingApi::handleSetDefaults(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	if(!body.is_object()) {
		JsonUtil::throwError("settings", JsonException::ERROR_INVALID, "The request must be an object of keys and values");
	}

	std::vector<std::pair<ApiSettingItem*, json>> changes;
	for(const auto& e: body.items()) {
		auto* item = findItem(e.key());
		if(!item) {
			JsonUtil::throwError(e.key(), JsonException::ERROR_INVALID, "Setting not found");
		}
		changes.emplace_back(item, SettingUtils::validateValue(e.value(), *item));
	}

	auto& settings = session->getServer()->getSettings();
	for(auto& c: changes) {
		settings.setDefaultValue(*c.first, c.second);
	}

	return status::no_content;
}

}
}
