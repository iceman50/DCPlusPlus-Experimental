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

#ifndef DCPLUSPLUS_DCPP_WEB_ENTITY_MODULE_H
#define DCPLUSPLUS_DCPP_WEB_ENTITY_MODULE_H

#include <dcpp/web/api/ApiModule.h>

namespace dcpp {
namespace web {

/**
 * The part of an API module that serves one thing in a list of things ("hubs/5/...", "private_chat/<cid>/...").
 * The parent module passes it the requests for that id. Its events carry the id, and a client can listen for
 * an event on this thing alone (POST hubs/5/listeners/<event>) or on all of them (on the parent).
 */
class EntityModule : public SubscribableApiModule {
public:
	EntityModule(SubscribableApiModule* parent, const json& id) :
		SubscribableApiModule(parent->getSession(), parent->getSubscriptionAccess()), parent(parent), id(id) { }

	bool send(const std::string& event, const json& data) override {
		return sendRaw({ { "event", event }, { "data", data }, { "id", id } });
	}

	bool maybeSend(const std::string& event, const JsonCallback& dataF) override {
		if(!subscriptionActive(event)) {
			return false;
		}

		return send(event, dataF());
	}

	bool subscriptionActive(const std::string& event) const noexcept override {
		return parent->subscriptionActive(event) || SubscribableApiModule::subscriptionActive(event);
	}

	const json& getJsonId() const noexcept { return id; }

private:
	SubscribableApiModule* const parent;
	const json id;
};

}
}

#endif
