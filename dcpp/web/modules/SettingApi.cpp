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
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/SettingUtils.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/CoreSettings.h>

#include <algorithm>

namespace dcpp {
namespace web {

namespace {

std::mutex changedMutex;
SettingApi::CoreSettingsChanged coreChanged;

void notifyCoreChanged(unsigned effects) {
	SettingApi::CoreSettingsChanged f;
	{
		std::lock_guard<std::mutex> l(changedMutex);
		f = coreChanged;
	}

	if(f) {
		f(effects);
	}
}

typedef std::vector<std::pair<ApiSettingItem*, json>> Changes;

}

void SettingApi::setCoreSettingsChanged(CoreSettingsChanged f) {
	std::lock_guard<std::mutex> l(changedMutex);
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
	if(auto* item = CoreSettings::find(key)) {
		return item;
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

namespace {

/** Everything is checked before anything is changed. */
Changes parseChanges(const json& body, const std::function<ApiSettingItem* (const std::string&)>& find) {
	if(!body.is_object()) {
		JsonUtil::throwError("settings", JsonException::ERROR_INVALID, "The request must be an object of keys and values");
	}

	Changes changes;
	for(const auto& e: body.items()) {
		auto* item = find(e.key());
		if(!item) {
			JsonUtil::throwError(e.key(), JsonException::ERROR_INVALID, "Setting not found");
		}
		changes.emplace_back(item, SettingUtils::validateValue(e.value(), *item));
	}
	return changes;
}

std::vector<ApiSettingItem*> itemsOf(const Changes& changes) {
	std::vector<ApiSettingItem*> ret;
	for(const auto& c: changes) {
		ret.push_back(c.first);
	}
	return ret;
}

}

int SettingApi::run(ApiRequest& request, const std::vector<ApiSettingItem*>& items, std::function<json ()> work) {
	const bool core = std::any_of(items.begin(), items.end(), [](const ApiSettingItem* i) { return CoreSettings::isCore(*i); });
	if(core) {
		// The client's settings are used by the part of the client that runs on the core thread.
		return answerFromCore(request, std::move(work));
	}

	auto result = work();
	if(result.is_null()) {
		return status::no_content;
	}

	request.setResponseBody(result);
	return status::ok;
}

int SettingApi::handleGetDefinitions(ApiRequest& request) {
	const auto items = parseKeys(request.getRequestBody());
	return run(request, items, [items]() -> json {
		auto ret = json::array();
		for(auto* item: items) {
			ret.push_back(SettingUtils::serializeDefinition(*item));
		}
		return ret;
	});
}

int SettingApi::handleGetDefaults(ApiRequest& request) {
	const auto items = parseKeys(request.getRequestBody());
	return run(request, items, [items]() -> json {
		auto ret = json::object();
		for(auto* item: items) {
			ret[item->name] = item->getDefaultValue();
		}
		return ret;
	});
}

int SettingApi::handleGetValues(ApiRequest& request) {
	const auto& body = request.getRequestBody();

	auto mode = JsonUtil::getEnumFieldDefault("value_mode", body, "current", { "current", "force_auto", "force_manual" });
	if(JsonUtil::getOptionalFieldDefault<bool>("force_auto_values", body, false)) {
		mode = "force_auto";
	}

	const auto items = parseKeys(body);

	// Every account may read settings, since web interfaces need some of them. The ones that are or may
	// contain a password are only for accounts that may look at the settings.
	const bool secret = std::any_of(items.begin(), items.end(), [](const ApiSettingItem* i) {
		return i->type == ApiSettingItem::TYPE_PASSWORD || i->name == "socks_user" || i->name == "http_proxy";
	});
	if(secret && !request.getSession()->getUser()->hasPermission(Access::SETTINGS_VIEW)) {
		request.setResponseErrorStr("The permission settings_view is required to read these settings");
		return status::forbidden;
	}

	return run(request, items, [items, mode]() -> json {
		auto ret = json::object();
		for(auto* item: items) {
			if(mode != "force_manual" && item->usingAutoValue(mode == "force_auto")) {
				ret[item->name] = item->getAutoValue();
			} else {
				ret[item->name] = item->getValue();
			}
		}
		return ret;
	});
}

int SettingApi::handleSetValues(ApiRequest& request) {
	auto changes = parseChanges(request.getRequestBody(), [this](const std::string& k) { return findItem(k); });
	const auto items = itemsOf(changes);
	auto* server = session->getServer();

	return run(request, items, [server, changes = std::move(changes)]() -> json {
		auto& settings = server->getSettings();
		bool core = false;
		unsigned effects = CoreSettings::EFFECT_NONE;
		for(const auto& c: changes) {
			if(settings.find(c.first->name) == c.first) {
				settings.setValue(*c.first, c.second);
			} else {
				c.first->setValue(c.second);
				effects |= CoreSettings::getEffect(*c.first);
				core = true;
			}
		}

		settings.save();
		if(core) {
			CoreSettings::save();
			notifyCoreChanged(effects);
		}
		return json();
	});
}

int SettingApi::handleResetValues(ApiRequest& request) {
	const auto items = parseKeys(request.getRequestBody());
	auto* server = session->getServer();

	return run(request, items, [server, items]() -> json {
		auto& settings = server->getSettings();
		bool core = false;
		unsigned effects = CoreSettings::EFFECT_NONE;
		for(auto* item: items) {
			if(settings.find(item->name) == item) {
				settings.unset(*item);
			} else {
				item->unset();
				effects |= CoreSettings::getEffect(*item);
				core = true;
			}
		}

		settings.save();
		if(core) {
			CoreSettings::save();
			notifyCoreChanged(effects);
		}
		return json();
	});
}

int SettingApi::handleSetDefaults(ApiRequest& request) {
	auto changes = parseChanges(request.getRequestBody(), [this](const std::string& k) { return findItem(k); });
	const auto items = itemsOf(changes);
	auto* server = session->getServer();

	return run(request, items, [server, changes = std::move(changes)]() -> json {
		auto& settings = server->getSettings();
		for(const auto& c: changes) {
			if(settings.find(c.first->name) == c.first) {
				settings.setDefaultValue(*c.first, c.second);
			} else {
				c.first->setDefaultValue(c.second);
			}
		}
		return json();
	});
}

}
}
