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

#ifndef DCPLUSPLUS_DCPP_WEB_API_MODULE_H
#define DCPLUSPLUS_DCPP_WEB_API_MODULE_H

#include <dcpp/web/api/Access.h>
#include <dcpp/web/api/ApiRequest.h>
#include <dcpp/web/api/Forward.h>
#include <dcpp/web/api/Session.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>

namespace dcpp {
namespace web {

/**
 * One part of the API ("hubs", "queue", ...), with one instance per session. A module lists its
 * handlers: a method, the pieces of the path after the module name, the permission needed and
 * the function to call. The first handler whose pieces all match takes the request.
 */
class ApiModule {
public:
	/** A piece of the path: what it has to look like and the name it has in ApiRequest. */
	struct Param {
		std::string id;
		std::function<bool (const std::string&)> matches;

		/** Only this text. */
		static Param exact(const std::string& literal);
		/** Digits only: a numeric id. */
		static Param number(const std::string& id);
		/** Letters, digits and underscores. */
		static Param word(const std::string& id);
		/** 39 characters of 0-9 and A-Z: a TTH or a CID. */
		static Param base32(const std::string& id);
		/** Anything that isn't empty. */
		static Param any(const std::string& id);
	};

	typedef std::function<int (ApiRequest&)> HandlerF;

	struct RequestHandler {
		Access access;
		RequestMethod method;
		std::vector<Param> params;
		HandlerF f;
	};

	explicit ApiModule(Session* session);
	virtual ~ApiModule();

	ApiModule(const ApiModule&) = delete;
	ApiModule& operator=(const ApiModule&) = delete;

	/** Find the handler for the request, check the permission and run it. Returns the status code. */
	int handleRequest(ApiRequest& request);

	Session* getSession() const noexcept { return session; }
	std::vector<RequestHandler>& getRequestHandlers() noexcept { return requestHandlers; }

	/** Add a handler that calls a function; for helpers that add routes to the module they work for. */
	void addHandler(Access access, RequestMethod method, std::vector<Param> params, HandlerF f) {
		requestHandlers.push_back({ access, method, std::move(params), std::move(f) });
	}

	/**
	 * A timer for this module; its callback runs on a worker. The owner must stop it for good (stop(true))
	 * before it is destroyed, which waits for a callback that is running.
	 */
	std::shared_ptr<Timer> createTimer(std::function<void ()> callback, uint32_t intervalMs);

	/**
	 * Run a function on a worker thread, as long as the session still exists when it runs. Use this
	 * for work started from a core callback that should not run (or take locks) on that thread.
	 */
	void addAsyncTask(std::function<void ()> task);

protected:
	/** Add a handler that calls a member function of the module. */
	template<class T>
	void handler(Access access, RequestMethod method, std::vector<Param> params, int (T::*f)(ApiRequest&)) {
		requestHandlers.push_back({ access, method, std::move(params), [this, f](ApiRequest& r) {
			return (static_cast<T*>(this)->*f)(r);
		} });
	}

	Session* const session;

private:
	std::vector<RequestHandler> requestHandlers;
};

/**
 * A module that sends events to the session's WebSocket. Events are named; the client switches
 * them on and off with POST and DELETE on "listeners/<event>", which needs a socket.
 */
class SubscribableApiModule : public ApiModule, protected SessionListener {
public:
	typedef std::function<json ()> JsonCallback;

	SubscribableApiModule(Session* session, Access subscriptionAccess);
	~SubscribableApiModule() override;

	Access getSubscriptionAccess() const noexcept { return subscriptionAccess; }

	/** Whether the client has switched this event on. */
	virtual bool subscriptionActive(const std::string& name) const noexcept;
	bool subscriptionExists(const std::string& name) const noexcept { return subscriptions.find(name) != subscriptions.end(); }

	/** Send an event; false when the socket is gone or too slow. */
	virtual bool send(const std::string& event, const json& data);
	/** Send the raw JSON message. */
	bool sendRaw(const json& message);
	/** Send the event, and make its data, only when the client listens for it. */
	virtual bool maybeSend(const std::string& event, const JsonCallback& dataF);

protected:
	void createSubscription(const std::string& name);
	void createSubscriptions(const std::vector<std::string>& names);
	void setSubscriptionState(const std::string& name, bool enabled) noexcept;

private:
	int handleSubscribe(ApiRequest& request);
	int handleUnsubscribe(ApiRequest& request);
	const std::string& parseSubscription(ApiRequest& request);

	void on(SessionListener::SocketDisconnected) noexcept override;

	const Access subscriptionAccess;
	// The set of names never changes after the module is built; only the flags do.
	std::map<std::string, std::unique_ptr<std::atomic<bool>>> subscriptions;
};

}
}

#endif
