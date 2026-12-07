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

#ifndef DCPLUSPLUS_DCPP_WEB_MENU_API_H
#define DCPLUSPLUS_DCPP_WEB_MENU_API_H

#include <dcpp/web/api/HookApiModule.h>
#include <dcpp/web/modules/MenuService.h>

#include <string>
#include <vector>

namespace dcpp {
namespace web {

/**
 * "menus": context menu items that extensions provide. A client that shows a menu lists the items with
 * POST <menu>/list_grouped (this asks the subscribers of the <menu>_list_menuitems hook) and tells that one
 * was chosen with POST <menu>/select, which reaches the <menu>_menuitem_selected event of the session that
 * subscribed to it (the extension).
 */
class MenuApi : public HookApiModule, private MenuService::Listener {
public:
	explicit MenuApi(Session* session);
	~MenuApi() override;

	struct Menu {
		std::string id;
		/** Whether the menu is about a list of items (selected_ids). */
		bool selection;
		/** Whether the menu is about an item inside another one (entity_id). */
		bool entity;
	};

	static const std::vector<Menu>& menus();

private:
	int handleList(ApiRequest& request, const Menu& menu);
	int handleSelect(ApiRequest& request, const Menu& menu);

	void onMenuItemSelected(const std::string& menuId, const json& data) noexcept override;
};

}
}

#endif
