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

#ifndef DCPLUSPLUS_DCPP_WEB_MENU_SERVICE_H
#define DCPLUSPLUS_DCPP_WEB_MENU_SERVICE_H

#include <dcpp/web/api/Json.h>

#include <mutex>
#include <set>
#include <string>

namespace dcpp {
namespace web {

/**
 * Tells the "menus" module of every session that a menu item was chosen: the client that picks an item and
 * the extension that provided it are different sessions.
 */
class MenuService {
public:
	class Listener {
	public:
		virtual ~Listener() { }
		virtual void onMenuItemSelected(const std::string& menuId, const json& data) noexcept = 0;
	};

	void add(Listener* l) {
		std::lock_guard<std::mutex> g(mutex);
		listeners.insert(l);
	}

	void remove(Listener* l) {
		std::lock_guard<std::mutex> g(mutex);
		listeners.erase(l);
	}

	void fireSelected(const std::string& menuId, const json& data) {
		// Held while calling, so a listener can't go away under the call (it only queues the event).
		std::lock_guard<std::mutex> g(mutex);
		for(auto l: listeners) {
			l->onMenuItemSelected(menuId, data);
		}
	}

private:
	std::mutex mutex;
	std::set<Listener*> listeners;
};

}
}

#endif
