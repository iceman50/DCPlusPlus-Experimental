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

#ifndef DCPLUSPLUS_DCPP_WEB_SERVER_MANAGER_H
#define DCPLUSPLUS_DCPP_WEB_SERVER_MANAGER_H

#include <dcpp/core/Singleton.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/web/FileServer.h>
#include <dcpp/web/WebServerSettings.h>
#include <dcpp/web/api/ApiModule.h>
#include <dcpp/web/api/WebUserManager.h>
#include <dcpp/web/modules/EventLog.h>
#include <dcpp/web/modules/FavoriteHubService.h>
#include <dcpp/web/modules/HistoryStore.h>
#include <dcpp/web/modules/HubService.h>
#include <dcpp/web/modules/PrivateChatService.h>
#include <dcpp/web/modules/QueueService.h>
#include <dcpp/web/modules/SearchService.h>
#include <dcpp/web/api/HookService.h>
#include <dcpp/web/modules/FilelistService.h>
#include <dcpp/web/modules/MenuService.h>
#include <dcpp/web/modules/TempFileService.h>
#include <dcpp/web/modules/ViewFileService.h>
#include <dcpp/web/modules/TransferService.h>
#include <dcpp/web/server/TaskPool.h>
#include <dcpp/web/server/Timer.h>
#include <dcpp/web/server/WebServer.h>
#include <dcpp/web/server/WebTls.h>

#include <atomic>
#include <limits>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

namespace dcpp {
namespace web {

/** A request that arrived through the router, with what the router needs to know about the transport. */
struct RouterRequest {
	ApiRequest& apiRequest;
	bool isSecure;
	/** Set for WebSocket requests: attaches the socket to a session that has just been authenticated. */
	const std::function<void (const SessionPtr&)>* authenticationCallback;
	const std::string& ip;
};

/**
 * The web API: owns the server, the users, the settings and the modules, and turns requests into
 * calls on the session's modules. Nothing here listens until start() is called, and start() refuses
 * to run without an administrator account.
 */
class WebServerManager : public Singleton<WebServerManager>, private WebServerHandler, private TimerManagerListener {
public:
	typedef std::function<std::unique_ptr<ApiModule> (Session*)> ModuleFactory;

	/** The longest a deferred HTTP request waits for its answer. */
	static constexpr int deferredTimeoutSeconds = 60;
	/** A socket that hasn't logged in after this long is closed. */
	static constexpr int socketAuthTimeoutSeconds = 60;
	/** The largest body of an API request. */
	static constexpr size_t maxApiBodySize = 8 * 1024 * 1024;
	/** The largest body or WebSocket message taken from a client that hasn't signed in. */
	static constexpr size_t maxAnonymousSize = 64 * 1024;
	/** What may be held by WebSocket requests that wait for a thread, all clients together. */
	static constexpr size_t maxQueuedRequestBytes = 64 * 1024 * 1024;

	/** Where web-users.json and web-server.json are read and written (a folder, with a trailing separator). */
	void setConfigDir(const std::string& dir);
	void setResourcePath(const std::string& path) { fileServer.setResourcePath(path); }
	/** Where the generated certificate is kept. */
	void setCertificateDir(const std::string& dir) { certificateDir = dir; }

	void load();
	void save();

	/**
	 * Listen as the settings say. Returns false (and logs why) when the configuration is unusable or
	 * nothing could be opened. Loads nothing: call load() first.
	 */
	bool start();
	void stop();
	/**
	 * Stop the server and, with run, start it again, on a thread of its own (stopping can take a few
	 * seconds while connections close). For the user interface, which must not wait for that.
	 */
	void applyAsync(bool run);
	bool isRunning() const noexcept { return running; }

	WebUserManager& getUserManager() noexcept { return userManager; }
	WebServerSettings& getSettings() noexcept { return settings; }
	WebServer& getServer() noexcept { return server; }
	FileServer& getFileServer() noexcept { return fileServer; }
	EventLog& getEventLog() noexcept { return eventLog; }
	HistoryStore& getHistory() noexcept { return history; }
	FavoriteHubService& getFavoriteHubs() noexcept { return favoriteHubs; }
	TransferService& getTransfers() noexcept { return transfers; }
	QueueService& getQueue() noexcept { return queue; }
	SearchService& getSearch() noexcept { return search; }
	ViewFileService& getViewFiles() noexcept { return viewFiles; }
	TempFileService& getTempFiles() noexcept { return tempFiles; }
	FilelistService& getFilelists() noexcept { return filelists; }
	HookService& getHooks() noexcept { return hooks; }
	MenuService& getMenus() noexcept { return menus; }
	HubService& getHubService() noexcept { return hubService; }
	PrivateChatService& getPrivateChatService() noexcept { return privateChats; }

	/** The ports that were actually bound ("" when not listening). */
	std::string getPlainPort() const;
	std::string getTlsPort() const;
	/** SHA-256 of the TLS certificate, or "" when TLS isn't on. */
	std::string getTlsFingerprint() const;

	void registerModule(const std::string& name, ModuleFactory factory);
	std::unique_ptr<ApiModule> createModule(const std::string& name, Session* session) const;

	/** Run a function on a worker thread. */
	bool addAsyncTask(std::function<void ()> task);

	/** A timer whose callbacks run on the workers; start it with Timer::start. */
	std::shared_ptr<Timer> createTimer(std::function<void ()> callback, uint32_t intervalMs) { return timers.create(std::move(callback), intervalMs); }

	void log(const std::string& message, int severity) const;

	/** Route a request to the session's modules. Never throws. */
	int routeRequest(RouterRequest& request) noexcept;

	/** Remove expired sessions and refresh tokens, close sockets that never logged in, save what changed. */
	void runMaintenance(uint64_t tick, time_t now);

	/**
	 * A client says its user is at the keyboard (sessions/activity with user_active): that counts against the
	 * automatic away of an idle computer, the way pressing a key on this one does.
	 */
	void noteUserActivity() noexcept { lastUserActivity = GET_TICK(); }
	/** How long since a client last said its user was active; a large number when none did. */
	uint64_t getUserIdleMillis() const noexcept {
		const auto last = lastUserActivity.load();
		return last == 0 ? (std::numeric_limits<uint64_t>::max)() : GET_TICK() - last;
	}

	/** Called by the application when the whole client should exit (system/shutdown). */
	void setShutdownF(std::function<void ()> f) {
		std::lock_guard<std::mutex> l(mutex);
		shutdownF = std::move(f);
	}
	/** A copy: the function can be replaced from another thread at any time. */
	std::function<void ()> getShutdownF() const {
		std::lock_guard<std::mutex> l(mutex);
		return shutdownF;
	}

	typedef std::function<void (std::function<void ()>)> CoreExecutor;

	/**
	 * Where calls that change hubs and other core objects run. The client's windows own those objects and
	 * use them from the user interface thread, so the application gives that thread here; without an
	 * executor (tests, a headless run) the call runs at once on the calling thread.
	 */
	void setCoreExecutor(CoreExecutor f) {
		std::lock_guard<std::mutex> l(mutex);
		coreExecutor = std::move(f);
	}
	void runOnCore(std::function<void ()> f) const {
		CoreExecutor e;
		{
			std::lock_guard<std::mutex> l(mutex);
			e = coreExecutor;
		}

		if(e) {
			e(std::move(f));
		} else {
			f();
		}
	}

private:
	friend class Singleton<WebServerManager>;
	WebServerManager();
	~WebServerManager();

	struct SocketState;
	class ApplyThread;

	// WebServerHandler
	size_t maxBodySize(const HttpRequest& request, const ConnectionInfo& info) override;
	HttpResponse handleHttp(const HttpRequest& request, const ConnectionInfo& info) override;
	bool acceptWebSocket(const HttpRequest& request, const ConnectionInfo& info, HttpResponse& refusal) override;
	void webSocketOpened(const std::shared_ptr<WebSocketConnection>& socket, const HttpRequest& request) override;
	void webSocketMessage(const std::shared_ptr<WebSocketConnection>& socket, const std::string& text) override;
	void webSocketClosed(const std::shared_ptr<WebSocketConnection>& socket) override;

	// TimerManagerListener
	void on(TimerManagerListener::Second, uint64_t tick) noexcept override;

	HttpResponse handleApiHttp(const HttpRequest& request, const ConnectionInfo& info);
	/** The content of a viewed file (or a shared one) by its hash, at /view/<tth>. */
	HttpResponse handleViewHttp(const HttpRequest& request, const ConnectionInfo& info);
	/** An upload for "share/temp_shares": POST /temp with the file as the body and its name in X-File-Name. */
	HttpResponse handleTempHttp(const HttpRequest& request, const ConnectionInfo& info);
	void handleSocketRequest(const std::shared_ptr<WebSocketConnection>& socket, const std::string& text);
	static void sendSocketResponse(const std::shared_ptr<WebSocketConnection>& socket, int callbackId, int code, const json& data, const json& error);
	int routeAuthRequest(RouterRequest& request);
	void onSocketAuthenticated(const SessionPtr& session, const std::shared_ptr<WebSocketConnection>& socket);
	void detachSocket(const std::shared_ptr<WebSocketConnection>& socket);
	void onSessionRemoved(const SessionPtr& session, bool userChanged);
	static bool sameOrigin(const HttpRequest& request);

	class SessionWatcher;

	WebServerSettings settings;
	WebUserManager userManager;
	FileServer fileServer;
	EventLog eventLog;
	HistoryStore history;
	HubService hubService;
	FavoriteHubService favoriteHubs;
	PrivateChatService privateChats;
	TransferService transfers;
	QueueService queue;
	SearchService search;
	ViewFileService viewFiles;
	TempFileService tempFiles;
	FilelistService filelists;
	HookService hooks;
	MenuService menus;
	/** Before the pool: tasks it drops take their bytes off this. */
	std::atomic<size_t> queuedRequestBytes { 0 };
	TaskPool pool;
	TimerService timers;
	WebServer server;
	std::unique_ptr<SessionWatcher> watcher;

	std::string configDir;
	std::string certificateDir;
	std::unique_ptr<WebTlsContext> tls;
	std::string plainPort, tlsPort;

	std::atomic<bool> running { false };
	/** Set while stop() runs, so that requests waiting for an answer give up. */
	std::atomic<bool> stopping { false };
	std::atomic<bool> timerAdded { false };
	std::atomic<int> maintenanceCounter { 0 };
	std::function<void ()> shutdownF;
	CoreExecutor coreExecutor;

	std::atomic<uint64_t> lastUserActivity { 0 };
	mutable std::mutex mutex;
	std::map<std::string, ModuleFactory> factories;
	std::map<uint64_t, std::shared_ptr<WebSocketConnection>> sockets;
	std::mutex lifecycleMutex;
	std::mutex applyMutex;
	std::unique_ptr<ApplyThread> applyThread;

};

}
}

#endif
