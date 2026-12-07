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
#include <dcpp/web/api/HookApiModule.h>

#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/Json.h>

namespace dcpp {
namespace web {

class HookApiModule::Watcher : public SessionListener {
public:
	explicit Watcher(HookApiModule& module) : module(module) { }

	void on(SocketDisconnected) noexcept override {
		// The subscribers answer over the socket, so they go with it.
		module.unsubscribeAll();
	}

private:
	HookApiModule& module;
};

HookApiModule::HookApiModule(Session* s, Access subscriptionAccess, Access hookAccess) :
	SubscribableApiModule(s, subscriptionAccess), watcher(new Watcher(*this))
{
	handler(hookAccess, METHOD_GET, { Param::exact("hooks"), Param::any("hook_id") }, &HookApiModule::handleListHook);
	handler(hookAccess, METHOD_POST, { Param::exact("hooks"), Param::any("hook_id") }, &HookApiModule::handleSubscribeHook);
	handler(hookAccess, METHOD_DELETE, { Param::exact("hooks"), Param::any("hook_id") }, &HookApiModule::handleUnsubscribeHook);
	handler(hookAccess, METHOD_POST, { Param::exact("hooks"), Param::any("hook_id"), Param::number("completion_id"), Param::exact("resolve") }, &HookApiModule::handleResolve);
	handler(hookAccess, METHOD_POST, { Param::exact("hooks"), Param::any("hook_id"), Param::number("completion_id"), Param::exact("reject") }, &HookApiModule::handleReject);

	session->addListener(watcher.get());
}

HookApiModule::~HookApiModule() {
	session->removeListener(watcher.get());
	unsubscribeAll();
}

HookService& HookApiModule::getHooks() const noexcept {
	return session->getServer()->getHooks();
}

void HookApiModule::createHook(const std::string& hookId) {
	hookIds.insert(hookId);
}

bool HookApiModule::hookActive(const std::string& hookId) const {
	return getHooks().hasSubscribers(hookId);
}

HookService::Outcome HookApiModule::fireHook(const std::string& hookId, int timeoutSeconds, const JsonCallback& dataF) const {
	if(!hookActive(hookId)) {
		return HookService::Outcome();
	}

	return getHooks().fire(hookId, timeoutSeconds, dataF());
}

void HookApiModule::unsubscribeAll() {
	std::map<std::string, std::string> old;
	{
		std::lock_guard<std::mutex> l(hookMutex);
		old.swap(own);
	}

	for(const auto& o: old) {
		getHooks().unsubscribe(o.first, o.second, session->getId());
	}
}

const std::string& HookApiModule::parseHook(ApiRequest& request, bool needSocket) const {
	if(needSocket && !session->hasSocket()) {
		throw RequestException(status::precondition_required, "Socket required");
	}

	const auto& hook = request.getStringParam("hook_id");
	if(hookIds.find(hook) == hookIds.end()) {
		throw RequestException(status::not_found, "No such hook: " + hook);
	}
	return hook;
}

int HookApiModule::handleListHook(ApiRequest& request) {
	const auto& hook = parseHook(request, true);

	auto list = json::array();
	for(const auto& s: getHooks().getSubscribers(hook)) {
		list.push_back({ { "id", s.id }, { "name", s.name } });
	}

	request.setResponseBody(list);
	return status::ok;
}

int HookApiModule::handleSubscribeHook(ApiRequest& request) {
	const auto hook = parseHook(request, true);
	const auto& body = request.getRequestBody();

	HookService::Subscriber subscriber;
	subscriber.hookId = hook;
	subscriber.id = JsonUtil::getField<std::string>("id", body, false);
	subscriber.name = JsonUtil::getField<std::string>("name", body, false);
	subscriber.sessionId = session->getId();

	// Subscribing again replaces what this session had.
	{
		std::string previous;
		{
			std::lock_guard<std::mutex> l(hookMutex);
			auto i = own.find(hook);
			if(i != own.end()) {
				previous = i->second;
				own.erase(i);
			}
		}
		if(!previous.empty()) {
			getHooks().unsubscribe(hook, previous, session->getId());
		}
	}

	if(!getHooks().subscribe(subscriber)) {
		throw RequestException(status::conflict, "The hook has a subscriber with the ID " + subscriber.id + " already");
	}

	std::lock_guard<std::mutex> l(hookMutex);
	own[hook] = subscriber.id;
	return status::no_content;
}

int HookApiModule::handleUnsubscribeHook(ApiRequest& request) {
	const auto hook = parseHook(request, true);

	std::string id;
	{
		std::lock_guard<std::mutex> l(hookMutex);
		auto i = own.find(hook);
		if(i == own.end()) {
			throw RequestException(status::not_found, "This session has no subscription to " + hook);
		}
		id = i->second;
		own.erase(i);
	}

	getHooks().unsubscribe(hook, id, session->getId());
	return status::no_content;
}

int HookApiModule::handleResolve(ApiRequest& request) {
	return handleAnswer(request, false);
}

int HookApiModule::handleReject(ApiRequest& request) {
	return handleAnswer(request, true);
}

int HookApiModule::handleAnswer(ApiRequest& request, bool rejected) {
	parseHook(request, false);

	std::string error;
	const auto id = static_cast<int>(std::stol(request.getStringParam("completion_id")));
	if(!getHooks().complete(session->getId(), id, rejected, request.getRequestBody(), error)) {
		throw RequestException(status::not_found, error);
	}
	return status::no_content;
}

}
}
