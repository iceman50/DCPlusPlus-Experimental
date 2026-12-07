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
#include <dcpp/web/modules/MenuApi.h>

#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/Json.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>

namespace dcpp {
namespace web {

namespace {

const int MAX_MENU_NESTING = 6;

std::string hookIdOf(const std::string& menuId) {
	return menuId + "_list_menuitems";
}

json readIcon(const json& data) {
	const auto& icon = JsonUtil::rawField("icon", data, false);
	if(icon.is_null()) {
		return json::object();
	}

	if(!icon.is_object()) {
		JsonUtil::throwError("icon", JsonException::ERROR_INVALID, "Field must be an object");
	}

	for(const auto& e: icon.items()) {
		if(!e.value().is_string()) {
			JsonUtil::throwError("icon", JsonException::ERROR_INVALID, "The values of the icon must be strings");
		}
	}
	return icon;
}

json readItem(const json& data, const std::string& hookId, int level) {
	json item = {
		{ "id", JsonUtil::getField<std::string>("id", data, false) },
		{ "title", JsonUtil::getField<std::string>("title", data, false) },
		{ "icon", readIcon(data) },
		{ "hook_id", hookId },
	};

	const auto& urls = JsonUtil::rawField("urls", data, false);
	if(urls.is_null()) {
		item["urls"] = json::array();
	} else if(!urls.is_array() || std::any_of(urls.begin(), urls.end(), [](const json& u) { return !u.is_string(); })) {
		JsonUtil::throwError("urls", JsonException::ERROR_INVALID, "Field must be an array of strings");
	} else {
		item["urls"] = urls;
	}

	const auto& forms = JsonUtil::rawField("form_definitions", data, false);
	if(!forms.is_null() && !forms.is_array()) {
		JsonUtil::throwError("form_definitions", JsonException::ERROR_INVALID, "Field must be an array");
	}
	item["form_definitions"] = forms.is_null() || forms.empty() ? json() : forms;

	const auto& children = JsonUtil::rawField("children", data, false);
	if(!children.is_null() && !children.is_array()) {
		JsonUtil::throwError("children", JsonException::ERROR_INVALID, "Field must be an array");
	}

	if(children.is_array() && !children.empty()) {
		if(level == MAX_MENU_NESTING) {
			JsonUtil::throwError("children", JsonException::ERROR_INVALID, "Maximum menu level nesting of " + std::to_string(MAX_MENU_NESTING) + " exceeded");
		}

		auto list = json::array();
		for(const auto& c: children) {
			list.push_back(readItem(c, hookId, level + 1));
		}
		item["children"] = list;
	} else {
		item["children"] = json();
	}

	return item;
}

/** The items of a subscriber as a group of the menu. */
json readGroup(const HookService::Answer& answer) {
	const auto& data = answer.data;
	if(!data.is_object()) {
		JsonUtil::throwError("menuitems", JsonException::ERROR_MISSING, "Field is missing");
	}

	const auto& items = JsonUtil::rawField("menuitems", data, true);
	if(!items.is_array()) {
		JsonUtil::throwError("menuitems", JsonException::ERROR_INVALID, "Field must be an array");
	}

	auto list = json::array();
	for(const auto& i: items) {
		list.push_back(readItem(i, answer.subscriber.id, 1));
	}

	return {
		{ "id", answer.subscriber.id },
		{ "title", JsonUtil::getOptionalFieldDefault<std::string>("title", data, answer.subscriber.name) },
		{ "icon", readIcon(data) },
		{ "items", list },
	};
}

std::vector<std::string> readSupports(const json& body) {
	std::vector<std::string> ret;
	const auto& supports = JsonUtil::rawField("supports", body, false);
	if(supports.is_null()) {
		return ret;
	}

	if(!supports.is_array()) {
		JsonUtil::throwError("supports", JsonException::ERROR_INVALID, "Field must be an array");
	}

	for(const auto& s: supports) {
		if(!s.is_string()) {
			JsonUtil::throwError("supports", JsonException::ERROR_INVALID, "The values must be strings");
		}
		ret.push_back(s.get<std::string>());
	}
	return ret;
}

json readSelection(const Session& session, const json& body, const MenuApi::Menu& menu, json& entityId) {
	json selected;
	if(menu.selection) {
		selected = JsonUtil::rawField("selected_ids", body, true);
		if(!selected.is_array()) {
			JsonUtil::throwError("selected_ids", JsonException::ERROR_INVALID, "Field must be an array");
		}
	}

	if(menu.entity) {
		entityId = JsonUtil::rawField("entity_id", body, true);
		if(entityId.is_null()) {
			JsonUtil::throwError("entity_id", JsonException::ERROR_INVALID, "Field must not be empty");
		}
	}

	return selected;
}

json permissionsOf(const Session& session) {
	return WebUser::permissionsToStringList(session.getUser()->getPermissions());
}

}

const std::vector<MenuApi::Menu>& MenuApi::menus() {
	// Menus of everything: without an item, about a list of items, or about an item inside another one.
	static const std::vector<Menu> list = {
		{ "transfers", false, false },
		{ "queue", false, false },
		{ "share_roots", false, false },
		{ "events", false, false },
		{ "favorite_hubs", false, false },

		{ "queue_bundle", true, false },
		{ "queue_file", true, false },
		{ "transfer", true, false },
		{ "favorite_hub", true, false },
		{ "extension", true, false },
		{ "share_root", true, false },

		{ "user", true, false },
		{ "hinted_user", true, false },

		{ "hub", true, false },
		{ "search_instance", true, false },
		{ "private_chat", true, false },
		{ "filelist", true, false },
		{ "view_file", true, false },

		{ "hub_user", true, true },
		{ "filelist_item", true, true },
		{ "grouped_search_result", true, true },
		{ "hub_message_highlight", true, true },
		{ "private_chat_message_highlight", true, true },
	};
	return list;
}

MenuApi::MenuApi(Session* s) : HookApiModule(s, Access::ANY, Access::ANY) {
	for(const auto& menu: menus()) {
		createSubscription(menu.id + "_menuitem_selected");
		createHook(hookIdOf(menu.id));

		addHandler(Access::ANY, METHOD_POST, { Param::exact(menu.id), Param::exact("select") }, [this, &menu](ApiRequest& r) { return handleSelect(r, menu); });
		addHandler(Access::ANY, METHOD_POST, { Param::exact(menu.id), Param::exact("list_grouped") }, [this, &menu](ApiRequest& r) { return handleList(r, menu); });
	}

	session->getServer()->getMenus().add(this);
}

MenuApi::~MenuApi() {
	session->getServer()->getMenus().remove(this);
}

int MenuApi::handleList(ApiRequest& request, const Menu& menu) {
	const auto& body = request.getRequestBody();
	json entityId;
	const auto selected = readSelection(*session, body, menu, entityId);
	const auto supports = readSupports(body);

	auto* server = session->getServer();
	const auto hookId = hookIdOf(menu.id);
	auto groups = json::array();
	if(hookActive(hookId)) {
		const auto outcome = server->getHooks().fire(hookId,
			static_cast<int>(server->getSettings().get(WebServerSettings::LIST_MENUITEMS_HOOK_TIMEOUT).num()),
			{
				{ "selected_ids", selected },
				{ "permissions", permissionsOf(*session) },
				{ "entity_id", entityId },
				{ "supports", supports },
			});

		HookService::throwIfRejected(outcome);

		for(const auto& answer: outcome.answers) {
			try {
				auto group = readGroup(answer);
				if(!group["items"].empty()) {
					groups.push_back(std::move(group));
				}
			} catch(const std::exception& e) {
				// One extension that answers wrongly shouldn't take the other menus away.
				server->log("Invalid menu items from " + answer.subscriber.name + " for " + hookId + ": " + e.what(), LogMessage::SEV_ERROR);
			}
		}
	}

	request.setResponseBody(groups);
	return status::ok;
}

int MenuApi::handleSelect(ApiRequest& request, const Menu& menu) {
	const auto& body = request.getRequestBody();
	json entityId;
	const auto selected = readSelection(*session, body, menu, entityId);

	const auto hookId = JsonUtil::getField<std::string>("hook_id", body, false);
	const auto itemId = JsonUtil::getField<std::string>("menuitem_id", body, false);
	const auto supports = readSupports(body);

	const auto& values = JsonUtil::rawField("form_value", body, false);
	if(!values.is_null() && !values.is_object()) {
		JsonUtil::throwError("form_value", JsonException::ERROR_INVALID, "Field must be an object");
	}

	session->getServer()->getMenus().fireSelected(menu.id, {
		{ "hook_id", hookId },
		{ "menu_id", menu.id },
		{ "menuitem_id", itemId },
		{ "selected_ids", selected },
		{ "entity_id", entityId },
		{ "permissions", permissionsOf(*session) },
		{ "supports", supports },
		{ "form_values", values.is_null() ? json::object() : values },
	});

	return status::no_content;
}

void MenuApi::onMenuItemSelected(const std::string& menuId, const json& data) noexcept {
	maybeSend(menuId + "_menuitem_selected", [&] { return data; });
}

}
}
