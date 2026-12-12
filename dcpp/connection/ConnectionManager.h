/*
 * Copyright (C) 2001-2025 Jacek Sieka, arnetheduck on gmail point com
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

#ifndef DCPLUSPLUS_DCPP_CONNECTION_MANAGER_H
#define DCPLUSPLUS_DCPP_CONNECTION_MANAGER_H

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

#include <dcpp/connection/socket/BufferedSocket.h>
#include <dcpp/connection/ConnectionManagerListener.h>
#include <dcpp/connection/ConnectionType.h>
#include <dcpp/core/thread/CriticalSection.h>
#include <dcpp/user/HintedUser.h>
#include <dcpp/connection/MCN.h>
#include <dcpp/core/Singleton.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/connection/UserConnectionListener.h>

namespace dcpp {

using std::unique_ptr;
using std::unordered_map;
using std::vector;

class SocketException;

class ConnectionQueueItem {
public:
	enum State {
		CONNECTING,					// Recently sent request to connect
		WAITING,					// Waiting to send request to connect
		NO_DOWNLOAD_SLOTS,			// Not needed right now
		ACTIVE						// In one up/downmanager
	};

	ConnectionQueueItem(const HintedUser& user, ConnectionType type, const string& token = Util::emptyString);

	GETSET(string, token, Token);
	// Peer-supplied ADC token, retained for duplicate connection detection.
	GETSET(string, protocolToken, ProtocolToken);
	GETSET(string, pmRank, PMRank);
	GETSET(string, lastError, LastError);
	GETSET(uint64_t, lastAttempt, LastAttempt);
	GETSET(int, errors, Errors); // Number of connection errors, or -1 after a protocol error
	GETSET(State, state, State);
	GETSET(ConnectionType, type, Type);
	GETSET(MCNDownloadType, downloadType, DownloadType);
	GETSET(bool, mcn, MCN);
	GETSET(bool, running, Running);
	GETSET(int, maxRemoteConnections, MaxRemoteConnections);

	const HintedUser& getUser() const { return user; }

	bool operator==(const ConnectionQueueItem& rhs) const;
	bool operator==(const UserPtr& user) const;

private:
	HintedUser user;
};

/** The NMDC connections asked for with $ConnectToMe, by the nick that will connect. One nick may be
expected from several hubs at once: many users have the same nick on several hubs, and each of those
hubs gets its own $ConnectToMe. */
class ExpectedMap {
public:
	/** How long a $ConnectToMe waits for its connection; a peer that never connects leaves no entry for good. */
	static constexpr uint64_t EXPIRY = 3 * 60 * 1000;

	void add(const string& aNick, const string& aMyNick, const string& aHubUrl, uint64_t now) {
		Lock l(cs);
		auto range = expectedConnections.equal_range(aNick);
		for(auto i = range.first; i != range.second; ++i) {
			if(i->second.myNick == aMyNick && hubHintsEqual(i->second.hubUrl, aHubUrl)) {
				// Asked again: it waits from now, behind the hubs asked in the meantime.
				i->second.tick = now;
				i->second.order = ++lastOrder;
				return;
			}
		}
		expectedConnections.emplace(aNick, Expectation { aMyNick, aHubUrl, now, ++lastOrder });
	}

	size_t count(const string& aNick) const {
		Lock l(cs);
		return expectedConnections.count(aNick);
	}

	/** Take the expectation that a connection from aNick answers: the one from the hub the peer names in
	its $Lock (aReferrer, which it may leave out), or else the one asked for first. The others stay for the
	peer's other connections. @return myNick, hubUrl; both empty when nothing is expected from aNick */
	StringPair remove(const string& aNick, const string& aReferrer = Util::emptyString) {
		Lock l(cs);
		auto range = expectedConnections.equal_range(aNick);
		if(range.first == range.second)
			return make_pair(Util::emptyString, Util::emptyString);

		auto chosen = range.second;
		if(!aReferrer.empty()) {
			chosen = std::find_if(range.first, range.second, [&](const ExpectMap::value_type& i) {
				return isSameHub(i.second.hubUrl, aReferrer);
			});
		}
		if(chosen == range.second) {
			chosen = std::min_element(range.first, range.second, [](const ExpectMap::value_type& a, const ExpectMap::value_type& b) {
				return a.second.order < b.second.order;
			});
		}

		StringPair tmp(chosen->second.myNick, chosen->second.hubUrl);
		expectedConnections.erase(chosen);
		return tmp;
	}

	void expire(uint64_t now) {
		Lock l(cs);
		for(auto i = expectedConnections.begin(); i != expectedConnections.end();) {
			if(now >= i->second.tick + EXPIRY) {
				i = expectedConnections.erase(i);
			} else {
				++i;
			}
		}
	}

	/** Whether a hub address that a peer gives (the Ref= of its $Lock: a hub URL, or only its host and port)
	is the hub at hubUrl. The letter case, the protocol and NMDC's default port 411 don't matter. */
	static bool isSameHub(const string& hubUrl, const string& referrer);

private:
	struct Expectation {
		string myNick;
		string hubUrl;
		uint64_t tick;
		uint64_t order;
	};

	typedef std::unordered_multimap<string, Expectation> ExpectMap;
	ExpectMap expectedConnections;
	uint64_t lastOrder = 0;

	mutable CriticalSection cs;
};

/** Incoming NMDC connections that no hub asked for, by the hub that their $Lock names (Ref=). A hub
that floods an address with connections sends users who name it, so each hub is logged at its first
refused connection, then once a minute with how many more came. */
class RefusedConnections {
public:
	/** Hubs counted apart at once; connections that name yet other hubs are counted together. */
	static constexpr size_t MAX_HUBS = 50;
	/** Connections in a minute that make a hub's count a warning. */
	static constexpr size_t FLOOD = 10;
	/** A hub that sends no connection for this long is logged again at its next one. */
	static constexpr uint64_t QUIET = 2 * 60 * 1000;
	/** The key of the connections that name yet other hubs. */
	static const string OTHER_HUBS;

	/** Counts a connection that names hub (empty when it names none).
	@return whether to log it now: the first from that hub for a while */
	bool add(const string& hub, uint64_t now) {
		Lock l(cs);
		auto i = hubs.find(hub);
		if(i == hubs.end() && hubs.size() >= MAX_HUBS) {
			i = hubs.find(OTHER_HUBS);
			if(i == hubs.end()) {
				i = hubs.emplace(OTHER_HUBS, Entry()).first;
			}
			++i->second.pending;
			i->second.lastSeen = now;
			return false;
		}
		if(i != hubs.end()) {
			++i->second.pending;
			i->second.lastSeen = now;
			return false;
		}
		hubs[hub].lastSeen = now;
		return true;
	}

	/** The hubs that sent connections since they were last logged, and how many; forgets quiet hubs. */
	vector<std::pair<string, size_t>> flush(uint64_t now) {
		vector<std::pair<string, size_t>> ret;
		Lock l(cs);
		for(auto i = hubs.begin(); i != hubs.end();) {
			if(i->second.pending > 0) {
				ret.emplace_back(i->first, i->second.pending);
				i->second.pending = 0;
				++i;
			} else if(now - i->second.lastSeen >= QUIET) {
				i = hubs.erase(i);
			} else {
				++i;
			}
		}
		std::sort(ret.begin(), ret.end());
		return ret;
	}

private:
	struct Entry {
		size_t pending = 0;
		uint64_t lastSeen = 0;
	};
	unordered_map<string, Entry> hubs;

	mutable CriticalSection cs;
};

class ConnectionManager :
	public Singleton<ConnectionManager>,
	public Speaker<ConnectionManagerListener>,
	private TimerManagerListener,
	private UserConnectionListener
{
public:
	string makeToken() const;
	void addToken(const string& token, const OnlineUser& user, ConnectionType type);
	static constexpr uint64_t PM_CONNECT_TIMEOUT = 30 * 1000;
	void cancelPMConnect(const HintedUser& user, const string& token);

	void nmdcExpect(const string& aNick, const string& aMyNick, const string& aHubUrl) {
		expectedConnections.add(aNick, aMyNick, aHubUrl, GET_TICK());
	}

	void nmdcConnect(const string& aServer, const string& aPort, const string& aMyNick, const string& hubUrl, const string& encoding);
	void adcConnect(const OnlineUser& aUser, const string& aPort, const string& aToken, bool secure);
	void adcConnect(const OnlineUser& aUser, const string& aPort, const string& localPort, BufferedSocket::NatRoles natRole, const string& aToken, bool secure);

	void getDownloadConnection(const HintedUser& aUser, bool smallSlot = false);
	void onDownloadStarted(const UserConnection& connection);
	void onDownloadIdle(const UserConnection& connection);
	void force(const UserPtr& aUser);

	void disconnect(const UserPtr& user); // disconnect all transfers for the user
	void disconnect(const UserPtr& user, ConnectionType type);
	void disconnectUploads(const string& hubUrl);
	/** Close the uploads on the hubs the predicate picks; it is called without the lock held. */
	void disconnectUploads(const std::function<bool (const string& hubUrl)>& matches);
	void disconnectExtraMCNUpload(const UserPtr& user, const UserConnection* except = nullptr);
	void disconnectAll(); // disconnect all transfers for all users

	// Used when handing a parked CCPM connection to a newly registered
	// listener. The check is serialized with PM queue removal so a successful
	// result guarantees that any later Removed event can reach that listener.
	bool isPMConnectionActive(const UserPtr& user, const string& token) const noexcept;

	void shutdown();

	/** Find a suitable port to listen on, and start doing it */
	void listen();
	void disconnect() noexcept;

	const string& getPort() const;
	const string& getSecurePort() const;

private:

	class Server : public Thread {
	public:
		Server(bool secure, const string& port_, const string& ipv4, const string& ipv6);
		virtual ~Server() { die = true; join(); }

		const string& getPort() const { return port; }

	private:
		virtual int run() noexcept;

		Socket sock;
		string port;
		bool secure;
		std::atomic_bool die;
	};

	friend class Server;

	mutable CriticalSection cs;
	// Serialize CCPM admission and its notifications without holding cs across listeners.
	CriticalSection pmAdmissionCS;

	/** All ConnectionQueueItems */
	vector<ConnectionQueueItem> cqis[CONNECTION_TYPE_LAST],
		&downloads; // shortcut

	/** All active connections */
	UserConnectionList userConnections;

	StringList features;
	StringList adcFeatures;

	struct TokenInfo {
		CID cid;
		ConnectionType type;
		string hubUrl;
		uint64_t created = GET_TICK();
	};
	using TokenMap = std::unordered_multimap<string, TokenInfo>;
	TokenMap tokens;
	// Callers hold cs. Protocol tokens are scoped to the peer that supplied them.
	TokenMap::iterator findToken(const string& token, const CID& cid);
	void eraseToken(const string& token, const CID& cid);
	struct RemovedDownloadInfo {
		CID cid;
		uint64_t tick;
	};
	unordered_map<string, RemovedDownloadInfo> removedDownloadTokens;
	uint64_t nextPMConnectionId = 0;

	ExpectedMap expectedConnections;
	RefusedConnections refusedConnections;

	struct IncomingFloodState {
		uint64_t windowStart = 0;
		size_t attempts = 0;
	};
	unordered_map<string, IncomingFloodState> incomingFlood;
	unordered_set<string> hubsBlockingCC;

	unique_ptr<Server> server;
	unique_ptr<Server> secureServer;

	std::atomic_bool shuttingDown;

	friend class Singleton<ConnectionManager>;
	ConnectionManager();

	virtual ~ConnectionManager() { shutdown(); }

	UserConnection* getConnection(bool aNmdc, bool secure) noexcept;
	void putConnection(UserConnection* aConn);

	void addDownloadConnection(UserConnection* uc);
	void addNewConnection(UserConnection* uc, ConnectionType type);
	/** Find the user an NMDC connection is from, by its $MyNick (and, for one we asked for, the hub its $Lock names). */
	void identifyNmdc(UserConnection* aSource, const string& aNick, const string& aReferrer);
	/** Logs an incoming NMDC connection that no hub asked for, with the hub it names (see RefusedConnections). */
	void logRefused(UserConnection* aSource, const string& aNick, const string& aReferrer);
	void logRefusedCounts(uint64_t aTick);

	ConnectionQueueItem& getCQI(const HintedUser& user, ConnectionType type, const string& token = Util::emptyString);
	void putCQI(ConnectionQueueItem& cqi);

	void accept(const Socket& sock, bool secure) noexcept;
	bool allowIncomingConnection(const string& remoteIp, uint64_t now);

	bool checkKeyprint(UserConnection* aSource);
	pair<bool, ConnectionType> checkToken(UserConnection* uc);
	bool checkDownload(const UserConnection* uc) const;
	bool wasRemovedDownload(const string& token, const CID& cid) const;
	bool allowNewMCN(const HintedUser& user, bool smallSlot) const;
	StringList getDownloadRoutes(const HintedUser& user, MCNDownloadType type) const;
	void removeExtraMCN(ConnectionQueueItem& current, unique_ptr<ConnectionQueueItem>& removedEvent);

	void failed(UserConnection* aSource, const string& aError, bool protocolError);

	bool checkHubCCBlock(const string& aServer, const string& aPort, const string& aHubUrl);

	// UserConnectionListener
	virtual void on(Connected, UserConnection*) noexcept;
	virtual void on(Failed, UserConnection*, const string&) noexcept;
	virtual void on(ProtocolError, UserConnection*, const string&) noexcept;
	virtual void on(CLock, UserConnection*, const string&, const string&) noexcept;
	virtual void on(Key, UserConnection*, const string&) noexcept;
	virtual void on(Direction, UserConnection*, const string&, const string&) noexcept;
	virtual void on(MyNick, UserConnection*, const string&) noexcept;
	virtual void on(Supports, UserConnection*, const StringList&) noexcept;

	virtual void on(AdcCommand::SUP, UserConnection*, const AdcCommand&) noexcept;
	virtual void on(AdcCommand::INF, UserConnection*, const AdcCommand&) noexcept;
	virtual void on(AdcCommand::STA, UserConnection*, const AdcCommand&) noexcept;

	// TimerManagerListener
	virtual void on(TimerManagerListener::Second, uint64_t aTick) noexcept;
	virtual void on(TimerManagerListener::Minute, uint64_t aTick) noexcept;

};

} // namespace dcpp

#endif // !defined(CONNECTION_MANAGER_H)
