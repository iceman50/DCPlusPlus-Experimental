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

#ifndef DCPLUSPLUS_DCPP_WEB_HOOK_API_MODULE_H
#define DCPLUSPLUS_DCPP_WEB_HOOK_API_MODULE_H

#include <dcpp/web/api/ApiModule.h>
#include <dcpp/web/api/HookService.h>

#include <map>
#include <mutex>
#include <set>
#include <string>

namespace dcpp {
namespace web {

/**
 * A module that has hooks. A client with a socket subscribes with POST hooks/<hook_id> { id, name } and
 * stops with DELETE; it answers what it is asked with POST hooks/<hook_id>/<completion_id>/resolve (the
 * body is the data of the answer) or /reject ({ reject_id, message }). GET hooks/<hook_id> lists the
 * subscribers of the hook (of every session).
 */
class HookApiModule : public SubscribableApiModule {
public:
	HookApiModule(Session* session, Access subscriptionAccess, Access hookAccess);
	~HookApiModule() override;

protected:
	/** Make a hook known to the module so clients can subscribe to it. */
	void createHook(const std::string& hookId);

	HookService& getHooks() const noexcept;

	/** Whether any client takes part in the hook. */
	bool hookActive(const std::string& hookId) const;
	/** Ask the subscribers of the hook (blocks); with none it returns at once, with nothing asked. */
	HookService::Outcome fireHook(const std::string& hookId, int timeoutSeconds, const JsonCallback& dataF) const;

private:
	int handleListHook(ApiRequest& request);
	int handleSubscribeHook(ApiRequest& request);
	int handleUnsubscribeHook(ApiRequest& request);
	int handleResolve(ApiRequest& request);
	int handleReject(ApiRequest& request);
	int handleAnswer(ApiRequest& request, bool rejected);

	const std::string& parseHook(ApiRequest& request, bool needSocket) const;
	void unsubscribeAll();

	class Watcher;
	std::unique_ptr<Watcher> watcher;

	std::set<std::string> hookIds;
	std::mutex hookMutex;
	/** The hooks this module subscribed to, with the id of the subscriber. */
	std::map<std::string, std::string> own;
};

}
}

#endif
