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
#include <dcpp/web/api/Session.h>

#include <dcpp/core/crypto/SecureRandom.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/web/api/ApiModule.h>
#include <dcpp/web/api/ApiRequest.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/server/WebServer.h>
#include <dcpp/web/WebServerManager.h>

namespace dcpp {
namespace web {

namespace {

LocalSessionId newId() {
	for(;;) {
		const auto id = static_cast<LocalSessionId>(SecureRandom::next64());
		if(id != 0) {
			return id;
		}
	}
}

}

Session::Session(const WebUserPtr& u, const std::string& t, SessionType type, WebServerManager* s,
	uint64_t maxInactivityMinutes, const std::string& address) :
	id(newId()), token(t), sessionType(type), ip(address), user(u), server(s),
	maxInactivity(maxInactivityMinutes * 60 * 1000), started(GET_TICK()), lastActivity(GET_TICK())
{
}

Session::~Session() {
	dcdebug("Web session %u was deleted\n", id);
}

void Session::updateActivity() noexcept {
	lastActivity = GET_TICK();
}

bool Session::isTimeout(uint64_t tick) const noexcept {
	if(hasSocket()) {
		return false;
	}
	return maxInactivity > 0 && lastActivity + maxInactivity < tick;
}

ApiModule* Session::getModule(const std::string& name) {
	std::lock_guard<std::mutex> l(moduleMutex);
	auto i = modules.find(name);
	if(i != modules.end()) {
		return i->second.get();
	}

	if(!server) {
		return nullptr;
	}

	auto m = server->createModule(name, this);
	if(!m) {
		return nullptr;
	}

	auto raw = m.get();
	modules.emplace(name, std::move(m));
	return raw;
}

int Session::handleRequest(ApiRequest& request) {
	auto m = getModule(request.getApiModule());
	if(!m) {
		request.setResponseErrorStr("Section not found");
		return status::not_found;
	}

	return m->handleRequest(request);
}

void Session::onSocketConnected(const std::shared_ptr<WebSocketConnection>& s) noexcept {
	{
		std::lock_guard<std::mutex> l(mutex);
		socket = s;
	}
	fire(SessionListener::SocketConnected(), s);
}

void Session::onSocketDisconnected() noexcept {
	{
		std::lock_guard<std::mutex> l(mutex);
		socket.reset();
	}

	// The expiry time counts from now if nothing else happens.
	updateActivity();
	fire(SessionListener::SocketDisconnected());
}

std::shared_ptr<WebSocketConnection> Session::getSocket() const noexcept {
	std::lock_guard<std::mutex> l(mutex);
	return socket;
}

bool Session::hasSocket() const noexcept {
	std::lock_guard<std::mutex> l(mutex);
	return socket && socket->isOpen();
}

bool Session::sendJson(const json& message) {
	auto s = getSocket();
	if(!s) {
		return false;
	}

	try {
		return s->send(dumpJson(message));
	} catch(const std::exception& e) {
		dcdebug("Web socket message not sent: %s\n", e.what());
		return false;
	}
}

}
}
