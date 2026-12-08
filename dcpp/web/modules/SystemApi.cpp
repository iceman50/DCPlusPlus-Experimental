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
#include <dcpp/web/modules/SystemApi.h>

#include <dcpp/core/thread/Thread.h>
#include <dcpp/core/version.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/CoreCall.h>

namespace dcpp {
namespace web {

namespace {

// The API's own version and feature level: what the stock web UI and other clients check.
constexpr int apiVersionNumber = 1;
constexpr int apiFeatureLevel = 10;

const time_t processStarted = time(nullptr);

enum { AWAY_OFF, AWAY_MANUAL, AWAY_IDLE_ONLY };

int currentAwayState() {
	if(!Util::getAway()) {
		return AWAY_OFF;
	}
	return Util::isIdleAway() ? AWAY_IDLE_ONLY : AWAY_MANUAL;
}

std::string hostName() {
#ifdef _WIN32
	char name[256] = { 0 };
	DWORD size = sizeof(name);
	if(GetComputerNameA(name, &size)) {
		return std::string(name, size);
	}
	return std::string();
#else
	char name[256] = { 0 };
	gethostname(name, sizeof(name) - 1);
	return name;
#endif
}

const char* platformName() {
#ifdef _WIN32
	return "win32";
#elif defined(__APPLE__)
	return "darwin";
#elif defined(__linux__)
	return "linux";
#elif defined(__FreeBSD__)
	return "freebsd";
#else
	return "other";
#endif
}

// Set while a stop or restart is on its way.
std::atomic<bool> actionPending { false };

// Stops or restarts from a thread of its own, because the thread that answered the request belongs to
// the server being stopped.
class SystemActionThread : public Thread {
public:
	explicit SystemActionThread(bool shutdown) : shutdown(shutdown) { }

	void begin() {
		start();
	}

protected:
	int run() override {
		sleep(500);
		auto* manager = WebServerManager::getInstance();
		if(shutdown) {
			const auto f = manager->getShutdownF();
			if(f) {
				f();
			}
		} else {
			manager->stop();
			manager->start();
		}
		actionPending = false;
		return 0;
	}

private:
	const bool shutdown;
};

std::mutex actionMutex;
std::unique_ptr<SystemActionThread> actionThread;

void runAction(bool shutdown) {
	std::lock_guard<std::mutex> l(actionMutex);
	// A pending one must not be waited for here: stopping the server waits for this thread.
	if(actionPending.exchange(true)) {
		throw RequestException(status::service_unavailable, "A restart or shutdown is already under way");
	}
	if(actionThread) {
		// The one before it has done its work and is returning.
		actionThread->join();
	}

	try {
		actionThread.reset(new SystemActionThread(shutdown));
		actionThread->begin();
	} catch(...) {
		actionThread.reset();
		actionPending = false;
		throw;
	}
}

}

SystemApi::SystemApi(Session* s) : SubscribableApiModule(s, Access::ANY), awayState(currentAwayState()) {
	createSubscriptions({ "away_state" });

	handler(Access::ANY, METHOD_GET, { Param::exact("stats") }, &SystemApi::handleGetStats);

	handler(Access::ANY, METHOD_GET, { Param::exact("away") }, &SystemApi::handleGetAwayState);
	handler(Access::ANY, METHOD_POST, { Param::exact("away") }, &SystemApi::handleSetAway);

	handler(Access::ADMIN, METHOD_POST, { Param::exact("restart_web") }, &SystemApi::handleRestartWeb);
	handler(Access::ADMIN, METHOD_POST, { Param::exact("shutdown") }, &SystemApi::handleShutdown);

	handler(Access::ANY, METHOD_GET, { Param::exact("system_info") }, &SystemApi::handleGetSystemInfo);

	TimerManager::getInstance()->addListener(this);
}

SystemApi::~SystemApi() {
	TimerManager::getInstance()->removeListener(this);
}

void SystemApi::on(TimerManagerListener::Second, uint64_t) noexcept {
	sendAwayChange();
}

void SystemApi::sendAwayChange() {
	const int state = currentAwayState();
	if(awayState.exchange(state) != state) {
		maybeSend("away_state", [] { return serializeAwayState(); });
	}
}

int SystemApi::handleRestartWeb(ApiRequest&) {
	runAction(false);
	return status::no_content;
}

int SystemApi::handleShutdown(ApiRequest&) {
	runAction(true);
	return status::no_content;
}

json SystemApi::serializeAwayState() {
	static const char* const ids[] = { "off", "manual", "idle" };
	return { { "id", ids[currentAwayState()] } };
}

int SystemApi::handleGetAwayState(ApiRequest& request) {
	request.setResponseBody(serializeAwayState());
	return status::ok;
}

int SystemApi::handleSetAway(ApiRequest& request) {
	const auto away = JsonUtil::getField<bool>("away", request.getRequestBody());
	return answerFromCore(request, [this, keep = request.getSession(), away]() -> json {
		Util::setAway(away);
		sendAwayChange();
		return serializeAwayState();
	});
}

int SystemApi::handleGetStats(ApiRequest& request) {
	auto* manager = session->getServer();
	request.setResponseBody({
		{ "server_threads", manager->getSettings().get(WebServerSettings::SERVER_THREADS).num() },
		{ "active_sessions", manager->getUserManager().getUserSessionCount() },
	});
	return status::ok;
}

json SystemApi::getSystemInfo() {
	return {
		{ "api_version", apiVersionNumber },
		{ "api_feature_level", apiFeatureLevel },
		{ "path_separator", PATH_SEPARATOR_STR },
		{ "platform", platformName() },
		{ "hostname", hostName() },
		{ "cid", ClientManager::getInstance()->getMyCID().toBase32() },
		{ "client_version", fullVersionString },
		{ "client_started", static_cast<int64_t>(processStarted) },
		{ "language", "en-US" },
	};
}

int SystemApi::handleGetSystemInfo(ApiRequest& request) {
	request.setResponseBody(getSystemInfo());
	return status::ok;
}

}
}
