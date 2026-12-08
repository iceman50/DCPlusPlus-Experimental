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
#include <dcpp/web/WebServerManager.h>

#include <dcpp/core/thread/Thread.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/SessionApi.h>
#include <dcpp/web/server/WebSocketCodec.h>

#include <algorithm>
#include <condition_variable>

namespace dcpp {
namespace web {

namespace {

constexpr int apiVersion = 1;

std::string lowerCopy(std::string s) {
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

bool isApiPath(const std::string& path) {
	return path.compare(0, 4, "/api") == 0 && (path.size() == 4 || path[4] == '/');
}

bool isViewPath(const std::string& path) {
	return path.compare(0, 6, "/view/") == 0;
}

bool isTempPath(const std::string& path) {
	return path == "/temp";
}

// The value of a query parameter (percent-decoded), or an empty string.
std::string queryParam(const std::string& query, const std::string& name) {
	size_t pos = 0;
	while(pos <= query.size()) {
		auto end = query.find('&', pos);
		if(end == std::string::npos) {
			end = query.size();
		}

		const auto pair = query.substr(pos, end - pos);
		const auto eq = pair.find('=');
		if(eq != std::string::npos && pair.compare(0, eq, name) == 0) {
			std::string value;
			if(percentDecode(pair.substr(eq + 1), value, true)) {
				return value;
			}
			return std::string();
		}
		pos = end + 1;
	}
	return std::string();
}

HttpResponse jsonError(int status, const std::string& message) {
	HttpResponse r;
	r.status = status;
	r.addHeader("Content-Type", "application/json");
	r.body = dumpJson(ApiRequest::toResponseErrorStr(message));
	return r;
}

void addSecurityHeaders(HttpResponse& r, bool api) {
	r.addHeader("X-Content-Type-Options", "nosniff");
	r.addHeader("Referrer-Policy", "no-referrer");
	r.addHeader("X-Frame-Options", "DENY");
	if(api) {
		r.addHeader("Cache-Control", "no-store");
	}
}

}

// The state of one WebSocket as the API sees it.
struct WebServerManager::SocketState {
	std::string urlPrefix;
	uint64_t created = 0;
	std::mutex mutex;
	SessionPtr session;

	SessionPtr getSession() {
		std::lock_guard<std::mutex> l(mutex);
		return session;
	}
};

// Tells the manager when a session goes away, so its socket can be detached.
class WebServerManager::SessionWatcher : public WebUserManagerListener {
public:
	explicit SessionWatcher(WebServerManager& m) : manager(m) { }

	void on(SessionRemoved, const SessionPtr& session, int reason) noexcept override {
		manager.onSessionRemoved(session, reason == static_cast<int>(WebUserManager::SessionRemovalReason::USER_CHANGED));
	}

private:
	WebServerManager& manager;
};

WebServerManager::WebServerManager() : userManager(this), hubService(this), favoriteHubs(this), privateChats(this), search(this), viewFiles(this), filelists(this), hooks(this), timers([this](std::function<void ()> f) { return addAsyncTask(std::move(f)); }), server(*this),
	watcher(new SessionWatcher(*this)) {
	userManager.addListener(watcher.get());

	const auto logF = [this](const std::string& message) { log(message, LogMessage::SEV_ERROR); };
	userManager.setLogF(logF);
	history.setLogF(logF);
	settings.setLogF(logF);
}

// Runs one stop-and-maybe-start for applyAsync.
class WebServerManager::ApplyThread : public Thread {
public:
	ApplyThread(WebServerManager& manager, bool run) : manager(manager), runAfter(run) { }

protected:
	int run() override {
		manager.stop();
		if(runAfter) {
			manager.start();
		}
		return 0;
	}

private:
	WebServerManager& manager;
	const bool runAfter;
};

void WebServerManager::applyAsync(bool run) {
	std::lock_guard<std::mutex> l(applyMutex);
	// A change made while the last one is still going waits for it.
	if(applyThread) {
		applyThread->join();
	}
	applyThread.reset(new ApplyThread(*this, run));
	applyThread->start();
}

WebServerManager::~WebServerManager() {
	{
		std::lock_guard<std::mutex> l(applyMutex);
		if(applyThread) {
			applyThread->join();
		}
	}
	stop();
	userManager.removeListener(watcher.get());
}

// ---- Setup ---------------------------------------------------------------------------------------

void WebServerManager::setConfigDir(const std::string& dir) {
	configDir = dir;
	if(!configDir.empty() && configDir.back() != PATH_SEPARATOR && configDir.back() != '/') {
		configDir += PATH_SEPARATOR;
	}

	settings.setConfigPath(configDir + "web-server.json");
	userManager.setConfigPath(configDir + "web-users.json");
	history.setConfigPath(configDir + "web-history.json");
	if(certificateDir.empty()) {
		certificateDir = configDir + "WebServer" + PATH_SEPARATOR;
	}
}

void WebServerManager::load() {
	settings.load();
	userManager.load();
	history.load();
}

void WebServerManager::save() {
	settings.save();
	userManager.save();
	history.save();
}

void WebServerManager::registerModule(const std::string& name, ModuleFactory factory) {
	std::lock_guard<std::mutex> l(mutex);
	factories[name] = std::move(factory);
}

std::unique_ptr<ApiModule> WebServerManager::createModule(const std::string& name, Session* session) const {
	ModuleFactory f;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = factories.find(name);
		if(i == factories.end()) {
			return nullptr;
		}
		f = i->second;
	}
	return f(session);
}

bool WebServerManager::addAsyncTask(std::function<void ()> task) {
	return pool.post(std::move(task));
}

void WebServerManager::log(const std::string& message, int severity) const {
	auto* lm = LogManager::getInstance();
	if(lm) {
		lm->message(message, static_cast<LogMessage::Severity>(severity), "Web server");
	}
}

std::string WebServerManager::getPlainPort() const {
	std::lock_guard<std::mutex> l(mutex);
	return plainPort;
}

std::string WebServerManager::getTlsPort() const {
	std::lock_guard<std::mutex> l(mutex);
	return tlsPort;
}

std::string WebServerManager::getTlsFingerprint() const {
	std::lock_guard<std::mutex> l(mutex);
	return tls ? tls->fingerprint() : std::string();
}

// ---- Start and stop ------------------------------------------------------------------------------

bool WebServerManager::start() {
	std::lock_guard<std::mutex> lifecycle(lifecycleMutex);
	if(running) {
		return true;
	}

	{
		const auto users = userManager.getUsers();
		const bool hasAdmin = std::any_of(users.begin(), users.end(), [](const WebUserPtr& u) { return u->isAdmin(); });
		if(!hasAdmin) {
			log("The web server was not started: no valid configuration was found (add at least one administrator account)", LogMessage::SEV_ERROR);
			return false;
		}
	}

	const int plain = settings.get(WebServerSettings::PLAIN_PORT).num();
	const int tlsPortNumber = settings.get(WebServerSettings::TLS_PORT).num();
	if(plain == 0 && tlsPortNumber == 0) {
		log("The web server was not started: both ports are 0 (disabled)", LogMessage::SEV_ERROR);
		return false;
	}

	stopping = false;
	pool.start(static_cast<size_t>(settings.get(WebServerSettings::SERVER_THREADS).num()));
	timers.start();

	WebServer::Limits limits;
	limits.pingIntervalMs = static_cast<uint32_t>(settings.get(WebServerSettings::PING_INTERVAL).num()) * 1000;
	limits.pongTimeoutMs = static_cast<uint32_t>(settings.get(WebServerSettings::PING_TIMEOUT).num()) * 1000;
	server.setLimits(limits);

	bool any = false;

	if(tlsPortNumber != 0) {
		try {
			auto context = WebTlsContext::create(settings.get(WebServerSettings::TLS_CERT_PATH).str(),
				settings.get(WebServerSettings::TLS_CERT_KEY_PATH).str(), certificateDir);
			const auto bound = server.listen(settings.get(WebServerSettings::TLS_BIND).str(), std::to_string(tlsPortNumber), context->get());
			{
				std::lock_guard<std::mutex> l(mutex);
				tls = std::move(context);
				tlsPort = bound;
			}
			any = true;
		} catch(const std::exception& e) {
			log("Failed to set up the web server's TLS port " + std::to_string(tlsPortNumber) + ": " + e.what() +
				" (is the port in use by another application?)", LogMessage::SEV_ERROR);
		}
	}

	if(plain != 0) {
		try {
			const auto bound = server.listen(settings.get(WebServerSettings::PLAIN_BIND).str(), std::to_string(plain), nullptr);
			{
				std::lock_guard<std::mutex> l(mutex);
				plainPort = bound;
			}
			any = true;
		} catch(const std::exception& e) {
			log("Failed to set up the web server's plain HTTP port " + std::to_string(plain) + ": " + e.what() +
				" (is the port in use by another application?)", LogMessage::SEV_ERROR);
		}
	}

	if(!any) {
		server.stop();
		timers.stop();
		pool.stop();
		return false;
	}

	if(TimerManager::getInstance() && !timerAdded.exchange(true)) {
		TimerManager::getInstance()->addListener(this);
	}

	running = true;
	eventLog.start();
	hubService.start();
	favoriteHubs.start();
	transfers.start();
	queue.start();
	search.start();
	viewFiles.start();
	tempFiles.start();
	filelists.start();
	hooks.start();
	privateChats.start();
	{
		std::string where;
		if(!getPlainPort().empty()) {
			where += "HTTP port " + getPlainPort();
		}
		if(!getTlsPort().empty()) {
			where += std::string(where.empty() ? "" : ", ") + "HTTPS port " + getTlsPort();
		}
		log("Web server started (" + where + ")", LogMessage::SEV_INFO);
	}
	return true;
}

void WebServerManager::stop() {
	std::lock_guard<std::mutex> lifecycle(lifecycleMutex);
	if(!running && !server.isListening()) {
		return;
	}
	stopping = true;
	running = false;

	if(timerAdded.exchange(false) && TimerManager::getInstance()) {
		TimerManager::getInstance()->removeListener(this);
	}

	// Connections end first: their threads are the ones that start work for the pool.
	server.stop();
	timers.stop();
	pool.stop();
	userManager.removeAllSessions();

	{
		std::lock_guard<std::mutex> l(mutex);
		sockets.clear();
		plainPort.clear();
		tlsPort.clear();
		tls.reset();
	}

	save();
	log("Web server stopped", LogMessage::SEV_INFO);
	eventLog.stop();
	privateChats.stop();
	hooks.stop();
	filelists.stop();
	tempFiles.stop();
	viewFiles.stop();
	search.stop();
	queue.stop();
	transfers.stop();
	favoriteHubs.stop();
	hubService.stop();
}

// ---- Periodic work -------------------------------------------------------------------------------

void WebServerManager::on(TimerManagerListener::Second, uint64_t tick) noexcept {
	if(++maintenanceCounter % 15 != 0 || !running) {
		return;
	}

	// The timer thread only hands the work over.
	pool.post([this, tick] { runMaintenance(tick, GET_TIME()); });
}

void WebServerManager::runMaintenance(uint64_t tick, time_t now) {
	userManager.checkExpired(tick, now);

	std::vector<std::shared_ptr<WebSocketConnection>> idle;
	{
		std::lock_guard<std::mutex> l(mutex);
		for(const auto& s: sockets) {
			auto state = std::static_pointer_cast<SocketState>(s.second->userData());
			if(state && !state->getSession() && tick - state->created > static_cast<uint64_t>(socketAuthTimeoutSeconds) * 1000) {
				idle.push_back(s.second);
			}
		}
	}

	for(const auto& s: idle) {
		s->close(ws::CloseCode::PolicyViolation, "Authentication timeout");
	}

	save();
}

// ---- Routing -------------------------------------------------------------------------------------

int WebServerManager::routeRequest(RouterRequest& request) noexcept {
	auto& api = request.apiRequest;

	if(api.getApiVersion() != apiVersion) {
		api.setResponseErrorStr("Unsupported API version");
		return status::precondition_failed;
	}

	int code;
	try {
		const auto& session = api.getSession();

		// Without a session only the login calls are possible.
		if(api.getApiModule() == "sessions" && !session) {
			return routeAuthRequest(request);
		}

		if(!session) {
			api.setResponseErrorStr("Not authorized");
			return status::unauthorized;
		}

		// A session made over TLS isn't used over plain HTTP (and the other way around): the token would travel unprotected.
		if(session->getSessionType() != Session::TYPE_BASIC_AUTH && (session->getSessionType() == Session::TYPE_SECURE) != request.isSecure) {
			api.setResponseErrorStr("Protocol mismatch");
			return status::not_acceptable;
		}

		session->updateActivity();
		code = session->handleRequest(api);
	} catch(const JsonException& e) {
		api.setResponseErrorJson(e.toJSON());
		code = status::unprocessable_entity;
	} catch(const RequestException& e) {
		api.setResponseErrorStr(e.what());
		code = e.getCode();
	} catch(const std::exception& e) {
		api.setResponseErrorStr(e.what());
		code = status::bad_request;
	} catch(...) {
		api.setResponseErrorStr("Unknown error");
		code = status::internal_server_error;
	}

	return code;
}

int WebServerManager::routeAuthRequest(RouterRequest& request) {
	auto& api = request.apiRequest;
	if(!api.getPathTokens().empty() && api.getPathTokenAt(0) == "authorize" && api.getMethod() == METHOD_POST) {
		return SessionApi::handleLogin(request);
	}
	if(!api.getPathTokens().empty() && api.getPathTokenAt(0) == "socket" && api.getMethod() == METHOD_POST) {
		return SessionApi::handleSocketConnect(request);
	}

	api.setResponseErrorStr("Invalid command/method (not authenticated)");
	return status::bad_request;
}

bool WebServerManager::sameOrigin(const HttpRequest& request) {
	const auto& origin = request.header("Origin");
	if(origin.empty()) {
		return true;
	}

	// A page from another site can make the browser send requests here; only pages served from this address may.
	auto authority = lowerCopy(origin);
	if(authority.compare(0, 7, "http://") == 0) {
		authority = authority.substr(7);
	} else if(authority.compare(0, 8, "https://") == 0) {
		authority = authority.substr(8);
	} else {
		return false;
	}

	return !authority.empty() && authority == lowerCopy(request.header("Host"));
}

// ---- HTTP ----------------------------------------------------------------------------------------

size_t WebServerManager::maxBodySize(const HttpRequest& request, const ConnectionInfo& info) {
	const bool api = isApiPath(request.path);
	const bool upload = isTempPath(request.path) && request.method == "POST";
	if(!api && !upload) {
		return 1024;
	}

	// A small body needs no look at who sends it; it is checked when the request is handled.
	const auto& length = request.header("Content-Length");
	if(request.header("Transfer-Encoding").empty() && Util::toInt64(length) <= static_cast<int64_t>(maxAnonymousSize)) {
		return maxAnonymousSize;
	}

	// Only a signed in client may make the server hold more than that.
	const auto& xAuthorization = request.header("X-Authorization");
	const auto& authorization = xAuthorization.empty() ? request.header("Authorization") : xAuthorization;
	if(authorization.empty() || !sameOrigin(request)) {
		return maxAnonymousSize;
	}

	SessionPtr session;
	try {
		session = userManager.parseHttpSession(authorization, info.ip);
	} catch(const std::exception&) {
		return maxAnonymousSize;
	}

	if(api) {
		return maxApiBodySize;
	}
	return session->getUser()->hasPermission(Access::FILESYSTEM_EDIT) ? TempFileService::maxFileSize : maxAnonymousSize;
}

HttpResponse WebServerManager::handleHttp(const HttpRequest& request, const ConnectionInfo& info) {
	const bool api = isApiPath(request.path);
	auto response = api ? handleApiHttp(request, info) : isViewPath(request.path) ? handleViewHttp(request, info) :
		isTempPath(request.path) ? handleTempHttp(request, info) : fileServer.handle(request);
	addSecurityHeaders(response, api);
	return response;
}

HttpResponse WebServerManager::handleViewHttp(const HttpRequest& request, const ConnectionInfo& info) {
	const auto text = [](int code, const std::string& message) {
		HttpResponse r;
		r.status = code;
		r.addHeader("Content-Type", "text/plain; charset=utf-8");
		r.addHeader("Cache-Control", "no-store");
		r.body = message;
		return r;
	};

	if(request.method != "GET" && request.method != "HEAD") {
		auto r = text(405, "Method not allowed");
		r.addHeader("Allow", "GET, HEAD");
		return r;
	}

	// The page that shows the file has no way to add a header to an image or a video, so the token may be in the address.
	SessionPtr session;
	{
		const auto& xAuthorization = request.header("X-Authorization");
		const auto& authorization = xAuthorization.empty() ? request.header("Authorization") : xAuthorization;
		try {
			if(!authorization.empty()) {
				session = userManager.parseHttpSession(authorization, info.ip);
			} else {
				const auto token = queryParam(request.query, "auth_token");
				if(!token.empty()) {
					session = userManager.getSession(token);
				}
			}
		} catch(const std::exception&) {
			session.reset();
		}
	}

	if(!session || !session->getUser()->hasPermission(Access::VIEW_FILES_VIEW)) {
		return text(status::unauthorized, "Not authorized");
	}

	if(session->getSessionType() != Session::TYPE_BASIC_AUTH && (session->getSessionType() == Session::TYPE_SECURE) != info.secure) {
		return text(status::not_acceptable, "Protocol mismatch");
	}
	session->updateActivity();

	auto tth = request.path.substr(6);
	tth = tth.substr(0, tth.find('/'));
	if(!ApiModule::Param::base32("tth").matches(tth)) {
		return text(status::bad_request, "Invalid TTH");
	}

	const auto path = viewFiles.getContentPath(TTHValue(tth));
	if(path.empty()) {
		return text(status::not_found, "No viewable file matching the TTH " + tth + " was found");
	}

	auto response = fileServer.serveLocalFile(request, path, Util::getFileName(path));
	response.addHeader("Content-Disposition", "inline");
	return response;
}

HttpResponse WebServerManager::handleTempHttp(const HttpRequest& request, const ConnectionInfo& info) {
	const auto text = [](int code, const std::string& message) {
		HttpResponse r;
		r.status = code;
		r.addHeader("Content-Type", "text/plain; charset=utf-8");
		r.addHeader("Cache-Control", "no-store");
		r.body = message;
		return r;
	};

	if(request.method != "POST") {
		auto r = text(405, "Method not allowed");
		r.addHeader("Allow", "POST");
		return r;
	}

	if(!sameOrigin(request)) {
		return text(status::forbidden, "Requests from other origins are not allowed");
	}

	SessionPtr session;
	{
		const auto& xAuthorization = request.header("X-Authorization");
		const auto& authorization = xAuthorization.empty() ? request.header("Authorization") : xAuthorization;
		try {
			if(!authorization.empty()) {
				session = userManager.parseHttpSession(authorization, info.ip);
			}
		} catch(const std::exception&) {
			session.reset();
		}
	}

	if(!session || !session->getUser()->hasPermission(Access::FILESYSTEM_EDIT)) {
		return text(status::unauthorized, "Not authorized");
	}

	if(session->getSessionType() != Session::TYPE_BASIC_AUTH && (session->getSessionType() == Session::TYPE_SECURE) != info.secure) {
		return text(status::not_acceptable, "Protocol mismatch");
	}
	session->updateActivity();

	if(request.body.empty()) {
		return text(status::bad_request, "The file is empty");
	}

	std::string id;
	try {
		id = tempFiles.add(request.header("X-File-Name"), request.body);
	} catch(const Exception& e) {
		return text(status::internal_server_error, e.getError());
	}

	HttpResponse r;
	r.status = 201;
	r.addHeader("Location", id);
	r.addHeader("Cache-Control", "no-store");
	return r;
}

HttpResponse WebServerManager::handleApiHttp(const HttpRequest& request, const ConnectionInfo& info) {
	if(!sameOrigin(request)) {
		return jsonError(status::forbidden, "Requests from other origins are not allowed");
	}

	json body;
	if(!request.body.empty()) {
		try {
			body = parseClientJson(request.body);
		} catch(const std::exception& e) {
			return jsonError(status::bad_request, std::string("Failed to parse JSON: ") + e.what());
		}
	}

	// X-Authorization first: a reverse proxy that does its own basic authentication replaces Authorization.
	SessionPtr session;
	{
		const auto& xAuthorization = request.header("X-Authorization");
		const auto& authorization = xAuthorization.empty() ? request.header("Authorization") : xAuthorization;
		if(!authorization.empty()) {
			try {
				session = userManager.parseHttpSession(authorization, info.ip);
			} catch(const std::exception& e) {
				return jsonError(status::unauthorized, e.what());
			}
		}
	}

	// A handler may answer later; the connection thread then waits for the answer.
	struct Deferred {
		std::mutex mutex;
		std::condition_variable cv;
		bool done = false;
		int code = 0;
		json data, error;
	};
	auto deferred = std::make_shared<Deferred>();
	bool isDeferred = false;

	try {
		ApiRequest apiRequest(request.path, request.method, std::move(body), session, [&isDeferred, deferred]() -> ApiCompletionF {
			isDeferred = true;
			return [deferred](int code, const json& data, const json& error) {
				{
					std::lock_guard<std::mutex> l(deferred->mutex);
					if(deferred->done) {
						return;
					}
					deferred->done = true;
					deferred->code = code;
					deferred->data = data;
					deferred->error = error;
				}
				deferred->cv.notify_all();
			};
		});

		RouterRequest routerRequest { apiRequest, info.secure, nullptr, info.ip };
		int code = routeRequest(routerRequest);

		json data = apiRequest.getResponseBody();
		json error = apiRequest.getResponseError();

		if(isDeferred && code == status::deferred) {
			std::unique_lock<std::mutex> l(deferred->mutex);
			// In short steps: the program closing must not wait for an answer that will never come.
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(deferredTimeoutSeconds);
			while(!deferred->done) {
				if(stopping) {
					deferred->done = true;
					return jsonError(status::service_unavailable, "The web server is stopping");
				}
				if(std::chrono::steady_clock::now() >= deadline) {
					deferred->done = true;
					return jsonError(504, "The request timed out");
				}
				deferred->cv.wait_for(l, std::chrono::milliseconds(200));
			}
			code = deferred->code;
			data = deferred->data;
			error = deferred->error;
		}

		HttpResponse r;
		r.status = code;
		const auto& payload = !error.is_null() ? error : data;
		if(!payload.is_null() && code != status::no_content) {
			r.addHeader("Content-Type", "application/json");
			r.body = dumpJson(payload);
		}
		return r;
	} catch(const std::invalid_argument& e) {
		return jsonError(status::bad_request, e.what());
	}
}

// ---- WebSocket -----------------------------------------------------------------------------------

bool WebServerManager::acceptWebSocket(const HttpRequest& request, const ConnectionInfo&, HttpResponse& refusal) {
	if(!isApiPath(request.path)) {
		refusal = jsonError(status::not_found, "WebSockets are served at /api/v1/");
		return false;
	}

	if(!sameOrigin(request)) {
		refusal = jsonError(status::forbidden, "Requests from other origins are not allowed");
		return false;
	}

	return true;
}

void WebServerManager::webSocketOpened(const std::shared_ptr<WebSocketConnection>& socket, const HttpRequest& request) {
	auto state = std::make_shared<SocketState>();
	state->urlPrefix = request.path;
	if(state->urlPrefix.back() != '/') {
		state->urlPrefix += '/';
	}
	state->created = GET_TICK();
	socket->setUserData(state);
	socket->setMaxMessage(maxAnonymousSize);

	std::lock_guard<std::mutex> l(mutex);
	sockets[socket->id()] = socket;
}

void WebServerManager::webSocketClosed(const std::shared_ptr<WebSocketConnection>& socket) {
	detachSocket(socket);

	std::lock_guard<std::mutex> l(mutex);
	sockets.erase(socket->id());
}

void WebServerManager::detachSocket(const std::shared_ptr<WebSocketConnection>& socket) {
	auto state = std::static_pointer_cast<SocketState>(socket->userData());
	if(!state) {
		return;
	}

	SessionPtr session;
	{
		std::lock_guard<std::mutex> l(state->mutex);
		session.swap(state->session);
	}

	// Only if the session still uses this socket: a newer one may have taken over.
	if(session && session->getSocket() == socket) {
		session->onSocketDisconnected();
	}
}

void WebServerManager::onSocketAuthenticated(const SessionPtr& session, const std::shared_ptr<WebSocketConnection>& socket) {
	auto state = std::static_pointer_cast<SocketState>(socket->userData());
	if(!state) {
		return;
	}

	// The socket belonged to another session: let that one go.
	SessionPtr previous;
	{
		std::lock_guard<std::mutex> l(state->mutex);
		previous = state->session;
		state->session = session;
	}
	if(previous && previous != session && previous->getSocket() == socket) {
		previous->onSocketDisconnected();
	}

	// A session has one socket: a newer one replaces the older.
	auto old = session->getSocket();
	if(old && old != socket) {
		auto oldState = std::static_pointer_cast<SocketState>(old->userData());
		if(oldState) {
			std::lock_guard<std::mutex> l(oldState->mutex);
			oldState->session.reset();
		}
		session->onSocketDisconnected();
		old->close(ws::CloseCode::PolicyViolation, "Another socket was connected to this session");
	}

	session->onSocketConnected(socket);
	socket->setMaxMessage(0);
}

void WebServerManager::onSessionRemoved(const SessionPtr& session, bool userChanged) {
	auto socket = session->getSocket();
	if(!socket) {
		return;
	}

	auto state = std::static_pointer_cast<SocketState>(socket->userData());
	if(state) {
		std::lock_guard<std::mutex> l(state->mutex);
		if(state->session == session) {
			state->session.reset();
		}
	}

	session->onSocketDisconnected();
	socket->setMaxMessage(maxAnonymousSize);

	if(userChanged) {
		socket->close(ws::CloseCode::Normal, "Re-authentication required");
	}
}

void WebServerManager::sendSocketResponse(const std::shared_ptr<WebSocketConnection>& socket, int callbackId, int code, const json& data, const json& error) {
	json j;
	if(callbackId > 0) {
		j["callback_id"] = callbackId;
	}
	j["code"] = code;

	if(!status::isOk(code)) {
		j["error"] = error.is_null() ? ApiRequest::toResponseErrorStr("Request failed") : error;
	} else if(!data.is_null()) {
		j["data"] = data;
	}

	socket->send(dumpJson(j));
}

void WebServerManager::webSocketMessage(const std::shared_ptr<WebSocketConnection>& socket, const std::string& text) {
	// Requests are handled by the pool: a slow one doesn't hold up the others, and the connection
	// thread keeps reading and answering pings.
	// The bytes are counted until the task is gone, run or dropped.
	std::shared_ptr<void> held;
	if(queuedRequestBytes.fetch_add(text.size()) + text.size() <= maxQueuedRequestBytes) {
		held = std::shared_ptr<void>(this, [size = text.size()](WebServerManager* m) { m->queuedRequestBytes -= size; });
	} else {
		queuedRequestBytes -= text.size();
	}

	if(!held || !pool.post([this, socket, text, held] { handleSocketRequest(socket, text); })) {
		try {
			json request = parseClientJson(text);
			sendSocketResponse(socket, JsonUtil::getOptionalFieldDefault<int>("callback_id", request, -1), status::service_unavailable,
				nullptr, ApiRequest::toResponseErrorStr("The server is busy"));
		} catch(const std::exception&) {
			sendSocketResponse(socket, -1, status::service_unavailable, nullptr, ApiRequest::toResponseErrorStr("The server is busy"));
		}
	}
}

void WebServerManager::handleSocketRequest(const std::shared_ptr<WebSocketConnection>& socket, const std::string& text) {
	auto state = std::static_pointer_cast<SocketState>(socket->userData());
	if(!state || !socket->isOpen()) {
		return;
	}

	int callbackId = -1;
	std::string method, path;
	json data;
	try {
		const auto request = parseClientJson(text);
		callbackId = JsonUtil::getOptionalFieldDefault<int>("callback_id", request, -1);
		path = request.at("path").get<std::string>();
		method = request.at("method").get<std::string>();
		data = JsonUtil::rawField("data", request, false);
	} catch(const std::exception& e) {
		sendSocketResponse(socket, callbackId, status::bad_request, nullptr,
			ApiRequest::toResponseErrorStr(std::string("Failed to parse JSON: ") + e.what()));
		return;
	}

	while(!path.empty() && path.front() == '/') {
		path.erase(0, 1);
	}

	bool isDeferred = false;
	try {
		ApiRequest apiRequest(state->urlPrefix + path, method, std::move(data), state->getSession(),
			[&isDeferred, socket, callbackId]() -> ApiCompletionF {
				isDeferred = true;
				return [socket, callbackId](int code, const json& d, const json& e) {
					sendSocketResponse(socket, callbackId, code, d, e);
				};
			});

		const std::function<void (const SessionPtr&)> authenticated = [this, socket](const SessionPtr& s) {
			onSocketAuthenticated(s, socket);
		};
		RouterRequest routerRequest { apiRequest, socket->secure(), &authenticated, socket->ip() };
		const int code = routeRequest(routerRequest);

		if(!isDeferred || code != status::deferred) {
			sendSocketResponse(socket, callbackId, code, apiRequest.getResponseBody(), apiRequest.getResponseError());
		}
	} catch(const std::invalid_argument& e) {
		sendSocketResponse(socket, callbackId, status::bad_request, nullptr, ApiRequest::toResponseErrorStr(e.what()));
	}
}

}
}
