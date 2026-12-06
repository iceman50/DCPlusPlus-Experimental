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
#include <dcpp/web/api/ApiModule.h>

#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/WebServerManager.h>

namespace dcpp {
namespace web {

// ---- Param ---------------------------------------------------------------------------------------

ApiModule::Param ApiModule::Param::exact(const std::string& literal) {
	return { literal, [literal](const std::string& s) { return s == literal; } };
}

ApiModule::Param ApiModule::Param::number(const std::string& id) {
	return { id, [](const std::string& s) {
		if(s.empty() || s.size() > 20) {
			return false;
		}
		for(char c: s) {
			if(c < '0' || c > '9') {
				return false;
			}
		}
		return true;
	} };
}

ApiModule::Param ApiModule::Param::word(const std::string& id) {
	return { id, [](const std::string& s) {
		if(s.empty()) {
			return false;
		}
		for(unsigned char c: s) {
			if(!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')) {
				return false;
			}
		}
		return true;
	} };
}

ApiModule::Param ApiModule::Param::base32(const std::string& id) {
	return { id, [](const std::string& s) {
		if(s.size() != 39) {
			return false;
		}
		for(char c: s) {
			if(!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))) {
				return false;
			}
		}
		return true;
	} };
}

ApiModule::Param ApiModule::Param::any(const std::string& id) {
	return { id, [](const std::string& s) { return !s.empty(); } };
}

// ---- ApiModule -----------------------------------------------------------------------------------

ApiModule::ApiModule(Session* s) : session(s) { }

ApiModule::~ApiModule() { }

namespace {

// Whether the path pieces fit the handler's parameters; fills in their names when they do.
bool matchParams(const ApiModule::RequestHandler& h, const ApiRequest::PathTokenList& tokens, ApiRequest::NamedParamMap& named) {
	if(h.method == METHOD_FORWARD) {
		if(tokens.size() < h.params.size()) {
			return false;
		}
	} else if(tokens.size() != h.params.size()) {
		return false;
	}

	for(size_t i = 0; i < h.params.size(); ++i) {
		if(!h.params[i].matches(tokens[i])) {
			return false;
		}
	}

	named.clear();
	for(size_t i = 0; i < h.params.size(); ++i) {
		named[h.params[i].id] = tokens[i];
	}
	return true;
}

}

int ApiModule::handleRequest(ApiRequest& request) {
	const RequestHandler* found = nullptr;
	bool pathMatched = false;	// for a better message when only the method is wrong

	for(const auto& h: requestHandlers) {
		ApiRequest::NamedParamMap named;
		if(!matchParams(h, request.getPathTokens(), named)) {
			continue;
		}

		if(h.method == request.getMethod() || h.method == METHOD_FORWARD) {
			request.setNamedParams(named);
			found = &h;
			break;
		}

		pathMatched = true;
	}

	if(!found) {
		if(pathMatched) {
			request.setResponseErrorStr("Method " + request.getMethodStr() + " is not supported for this handler");
			return status::method_not_allowed;
		}

		request.setResponseErrorStr("The supplied URL " + request.getRequestPath() + " doesn't match any method in this API module");
		return status::bad_request;
	}

	if(!session->getUser()->hasPermission(found->access)) {
		request.setResponseErrorStr("The permission " + accessToString(found->access) + " is required for accessing this method");
		return status::forbidden;
	}

	return found->f(request);
}

std::shared_ptr<Timer> ApiModule::createTimer(std::function<void ()> callback, uint32_t intervalMs) {
	return session->getServer()->createTimer(std::move(callback), intervalMs);
}

void ApiModule::addAsyncTask(std::function<void ()> task) {
	const auto id = session->getId();
	auto* server = session->getServer();
	server->addAsyncTask([server, id, task = std::move(task)] {
		// Holding the session keeps the module (and everything it points to) alive while the task runs.
		auto s = server->getUserManager().getSession(id);
		if(s) {
			task();
		}
	});
}

// ---- SubscribableApiModule -----------------------------------------------------------------------

SubscribableApiModule::SubscribableApiModule(Session* s, Access access) : ApiModule(s), subscriptionAccess(access) {
	handler(access, METHOD_POST, { Param::exact("listeners"), Param::word("listener_id_param") }, &SubscribableApiModule::handleSubscribe);
	handler(access, METHOD_DELETE, { Param::exact("listeners"), Param::word("listener_id_param") }, &SubscribableApiModule::handleUnsubscribe);

	s->addListener(this);
}

SubscribableApiModule::~SubscribableApiModule() {
	session->removeListener(this);
}

void SubscribableApiModule::createSubscription(const std::string& name) {
	dcassert(subscriptions.find(name) == subscriptions.end());
	subscriptions.emplace(name, std::unique_ptr<std::atomic<bool>>(new std::atomic<bool>(false)));
}

void SubscribableApiModule::createSubscriptions(const std::vector<std::string>& names) {
	for(const auto& n: names) {
		createSubscription(n);
	}
}

void SubscribableApiModule::setSubscriptionState(const std::string& name, bool enabled) noexcept {
	auto i = subscriptions.find(name);
	if(i != subscriptions.end()) {
		*i->second = enabled;
	}
}

bool SubscribableApiModule::subscriptionActive(const std::string& name) const noexcept {
	auto i = subscriptions.find(name);
	return i != subscriptions.end() && *i->second;
}

void SubscribableApiModule::on(SessionListener::SocketDisconnected) noexcept {
	// Events need a socket: after it is gone the client has to ask for them again.
	for(auto& s: subscriptions) {
		*s.second = false;
	}
}

const std::string& SubscribableApiModule::parseSubscription(ApiRequest& request) {
	if(!session->hasSocket()) {
		throw RequestException(status::precondition_required, "Socket required");
	}

	const auto& name = request.getStringParam("listener_id_param");
	if(!subscriptionExists(name)) {
		throw RequestException(status::not_found, "No such subscription: " + name);
	}

	return name;
}

int SubscribableApiModule::handleSubscribe(ApiRequest& request) {
	setSubscriptionState(parseSubscription(request), true);
	return status::no_content;
}

int SubscribableApiModule::handleUnsubscribe(ApiRequest& request) {
	setSubscriptionState(parseSubscription(request), false);
	return status::no_content;
}

bool SubscribableApiModule::sendRaw(const json& message) {
	return session->sendJson(message);
}

bool SubscribableApiModule::send(const std::string& event, const json& data) {
	return sendRaw({ { "event", event }, { "data", data } });
}

bool SubscribableApiModule::maybeSend(const std::string& event, const JsonCallback& dataF) {
	if(!subscriptionActive(event)) {
		return false;
	}

	return send(event, dataF());
}

}
}
