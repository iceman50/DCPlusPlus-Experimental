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
#include <dcpp/web/api/WebUserManager.h>

#include <dcpp/core/crypto/PasswordHash.h>
#include <dcpp/core/io/File.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/web/api/Json.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/server/WebEncoding.h>

#include <algorithm>

namespace dcpp {
namespace web {

namespace {

constexpr int configVersion = 1;
constexpr size_t maxRefreshTokensPerUser = 20;
constexpr size_t maxFloodEntries = 4096;
const char* const basicPrefix = "basic:";

// The cost of checking a password for a user that doesn't exist is the same as for one that does, so the
// time a login takes doesn't tell which user names exist.
bool verifyAgainstDummy(const std::string& password) {
	static const std::string dummy = PasswordHash::create("dummy");
	return PasswordHash::verify(password, dummy) && false;
}

}

// ---- Failed login counting -----------------------------------------------------------------------

class WebUserManager::FloodCounter {
public:
	bool isBlocked(const std::string& ip, uint64_t now) {
		std::lock_guard<std::mutex> l(mutex);
		auto i = failures.find(ip);
		if(i == failures.end()) {
			return false;
		}

		prune(i->second, now);
		if(i->second.empty()) {
			failures.erase(i);
			return false;
		}
		return i->second.size() >= static_cast<size_t>(WebUserManager::authFloodCount);
	}

	void addFailure(const std::string& ip, uint64_t now) {
		std::lock_guard<std::mutex> l(mutex);
		if(failures.size() >= maxFloodEntries && failures.find(ip) == failures.end()) {
			// Many addresses at once: forget the ones whose failures are old, and everything if that isn't enough.
			for(auto i = failures.begin(); i != failures.end();) {
				prune(i->second, now);
				i = i->second.empty() ? failures.erase(i) : std::next(i);
			}
			if(failures.size() >= maxFloodEntries) {
				failures.clear();
			}
		}

		auto& list = failures[ip];
		prune(list, now);
		list.push_back(now);
	}

private:
	static void prune(std::deque<uint64_t>& list, uint64_t now) {
		const uint64_t window = static_cast<uint64_t>(WebUserManager::authFloodPeriodSeconds) * 1000;
		while(!list.empty() && now - list.front() > window) {
			list.pop_front();
		}
	}

	std::mutex mutex;
	std::map<std::string, std::deque<uint64_t>> failures;
};

// ---- WebUserManager ------------------------------------------------------------------------------

WebUserManager::WebUserManager(WebServerManager* s) : server(s), floodCounter(new FloodCounter) { }

WebUserManager::~WebUserManager() { }

void WebUserManager::setLogF(LogF f) {
	std::unique_lock<std::shared_mutex> l(cs);
	logF = std::move(f);
}

void WebUserManager::setConfigPath(const std::string& path) {
	std::lock_guard<std::mutex> l(fileMutex);
	configPath = path;
}

void WebUserManager::log(const std::string& message) const {
	LogF f;
	{
		std::shared_lock<std::shared_mutex> l(cs);
		f = logF;
	}
	if(f) {
		f(message);
	}
}

// ---- Files ---------------------------------------------------------------------------------------

void WebUserManager::load() {
	std::string path;
	{
		std::lock_guard<std::mutex> l(fileMutex);
		path = configPath;
	}
	if(path.empty() || File::getSize(path) < 0) {
		return;
	}

	try {
		auto parsed = json::parse(File(path, File::READ, File::OPEN).read());
		if(parsed.at("version").get<int>() > configVersion) {
			throw std::invalid_argument("Config version " + std::to_string(parsed.at("version").get<int>()) + " is not supported");
		}

		const auto& settings = parsed.at("settings");
		std::unique_lock<std::shared_mutex> l(cs);

		auto usersJson = settings.find("users");
		if(usersJson != settings.end() && usersJson->is_array()) {
			for(const auto& u: *usersJson) {
				const auto name = u.value("username", std::string());
				const auto hash = u.value("password", std::string());
				if(!WebUser::validateUsername(name) || users.count(name)) {
					continue;
				}

				auto user = std::make_shared<WebUser>(name);
				if(!user->setPasswordHash(hash)) {
					// A password hash from another program can't be checked here: the user has to be made again.
					if(logF) {
						logF("The web user " + name + " has a password hash this version can't use; set a new password for the account");
					}
				}

				std::vector<std::string> permissions;
				auto p = u.find("permissions");
				if(p != u.end() && p->is_array()) {
					for(const auto& e: *p) {
						if(e.is_string()) {
							permissions.push_back(e.get<std::string>());
						}
					}
				}
				user->setPermissions(permissions);
				user->setLastLogin(u.value("last_login", static_cast<time_t>(0)));
				users.emplace(name, user);
			}
		}

		auto tokensJson = settings.find("refresh_tokens");
		if(tokensJson != settings.end() && tokensJson->is_array()) {
			const auto now = GET_TIME();
			for(const auto& t: *tokensJson) {
				const auto token = t.value("token", std::string());
				const auto name = t.value("username", std::string());
				const auto expires = t.value("expires_on", static_cast<time_t>(0));
				auto user = users.find(name);
				if(token.empty() || user == users.end() || expires < now) {
					continue;
				}
				refreshTokens[token] = TokenInfo { user->second, expires };
			}
		}
	} catch(const std::exception& e) {
		log("Failed to load the web users from " + path + ": " + e.what());
	}
}

void WebUserManager::save() {
	if(!dirty.exchange(false)) {
		return;
	}

	std::string path;
	{
		std::lock_guard<std::mutex> l(fileMutex);
		path = configPath;
	}
	if(path.empty()) {
		return;
	}

	// Held from taking the copy to writing it: of two saves at once the newer one must be written last.
	std::lock_guard<std::mutex> writing(saveMutex);

	json usersJson = json::array();
	json tokensJson = json::array();
	{
		std::shared_lock<std::shared_mutex> l(cs);
		for(const auto& u: users) {
			usersJson.push_back({
				{ "username", u.second->getUserName() },
				{ "password", u.second->getPasswordHash() },
				{ "last_login", u.second->getLastLogin() },
				{ "permissions", WebUser::permissionsToStringList(u.second->getPermissions()) },
			});
		}

		for(const auto& t: refreshTokens) {
			tokensJson.push_back({
				{ "token", t.first },
				{ "username", t.second.user->getUserName() },
				{ "expires_on", t.second.expiresOn },
			});
		}
	}

	json data = {
		{ "version", configVersion },
		{ "settings", { { "users", usersJson }, { "refresh_tokens", tokensJson } } },
	};

	std::lock_guard<std::mutex> l(fileMutex);
	try {
		File::ensureDirectory(path);
		const auto temp = path + ".tmp";
		{
			File f(temp, File::WRITE, File::CREATE | File::TRUNCATE);
			f.write(dumpJson(data, 2));
		}
		File::renameFile(temp, path);
	} catch(const std::exception& e) {
		dirty = true;
		log("Failed to save the web users to " + path + ": " + e.what());
	}
}

// ---- Logging in ----------------------------------------------------------------------------------

SessionPtr WebUserManager::authenticateSession(const std::string& userName, const std::string& password,
	Session::SessionType type, uint64_t maxInactivityMinutes, const std::string& ip)
{
	const auto now = GET_TICK();
	if(floodCounter->isBlocked(ip, now)) {
		log("Too many failed web logins from " + ip + "; logins from it are refused for a while");
		throw std::domain_error("Too many failed login attempts from this address; try again later");
	}

	auto user = getUser(userName);
	const bool ok = user ? user->matchPassword(password) : verifyAgainstDummy(password);
	if(!ok) {
		floodCounter->addFailure(ip, GET_TICK());
		throw std::domain_error("Invalid username or password");
	}

	return createSession(user, randomUuid(), type, maxInactivityMinutes, ip);
}

SessionPtr WebUserManager::authenticateWithRefreshToken(const std::string& refreshToken, Session::SessionType type,
	uint64_t maxInactivityMinutes, const std::string& ip)
{
	const auto key = sha256Hex(refreshToken);
	WebUserPtr user;
	{
		// A token works once: finding and removing it are one step, so two requests can't both use it.
		std::unique_lock<std::shared_mutex> l(cs);
		auto i = refreshTokens.find(key);
		if(i == refreshTokens.end() || i->second.expiresOn < GET_TIME()) {
			throw std::domain_error("Invalid refresh token");
		}

		user = i->second.user;
		refreshTokens.erase(i);
	}
	setDirty();

	return createSession(user, randomUuid(), type, maxInactivityMinutes, ip);
}

SessionPtr WebUserManager::parseHttpSession(const std::string& authorization, const std::string& ip) {
	std::string token;
	bool basic = false;

	if(authorization.compare(0, 6, "Basic ") == 0) {
		basic = true;
		if(!base64Decode(authorization.substr(6), token)) {
			throw std::domain_error("Invalid authorization token format");
		}
	} else if(authorization.compare(0, 7, "Bearer ") == 0) {
		token = authorization.substr(7);
	} else {
		token = authorization;
	}

	if(token.empty()) {
		throw std::domain_error("Invalid authorization token");
	}

	if(!basic) {
		// Sessions made from a Basic header have a key that is never handed out.
		if(token.compare(0, strlen(basicPrefix), basicPrefix) == 0) {
			throw std::domain_error("Invalid session token");
		}

		auto s = getSession(token);
		if(!s) {
			throw std::domain_error("Invalid session token");
		}
		return s;
	}

	// The key is a hash of the credentials, so the password is not kept in memory for as long as the session lives.
	const auto key = basicPrefix + sha256Hex(token);
	auto existing = getSession(key);
	if(existing) {
		return existing;
	}

	// User names have no colon, so the first one ends the name.
	const auto colon = token.find(':');
	if(colon == std::string::npos) {
		throw std::domain_error("Invalid authorization token format");
	}

	const auto userName = token.substr(0, colon);
	const auto password = token.substr(colon + 1);

	const auto now = GET_TICK();
	if(floodCounter->isBlocked(ip, now)) {
		log("Too many failed web logins from " + ip + "; logins from it are refused for a while");
		throw std::domain_error("Too many failed login attempts from this address; try again later");
	}

	auto user = getUser(userName);
	const bool ok = user ? user->matchPassword(password) : verifyAgainstDummy(password);
	if(!ok) {
		floodCounter->addFailure(ip, GET_TICK());
		throw std::domain_error("Invalid username or password");
	}

	return createSession(user, key, Session::TYPE_BASIC_AUTH, 60, ip);
}

SessionPtr WebUserManager::createSession(const WebUserPtr& user, const std::string& token, Session::SessionType type,
	uint64_t maxInactivityMinutes, const std::string& ip)
{
	auto session = std::make_shared<Session>(user, token, type, server, maxInactivityMinutes, ip);

	{
		std::unique_lock<std::shared_mutex> l(cs);

		// Two requests with the same credentials may both have found no session: the first one wins.
		if(type == Session::TYPE_BASIC_AUTH) {
			auto existing = sessionsByToken.find(token);
			if(existing != sessionsByToken.end()) {
				return existing->second;
			}
		}

		if(sessionsById.size() >= maxSessions) {
			throw std::domain_error("Too many sessions are open");
		}

		// Make sure the user still exists: it may have been removed while the password was checked.
		auto u = users.find(user->getUserName());
		if(u == users.end() || u->second != user) {
			throw std::domain_error("Invalid username or password");
		}

		sessionsByToken.emplace(token, session);
		sessionsById.emplace(session->getId(), session);
	}

	user->setLastLogin(GET_TIME());
	user->addSession();
	setDirty();

	fire(WebUserManagerListener::UserUpdated(), user);
	fire(WebUserManagerListener::SessionCreated(), session);
	return session;
}

std::string WebUserManager::createRefreshToken(const WebUserPtr& user) {
	const auto token = randomUuid();
	const auto expires = GET_TIME() + static_cast<time_t>(refreshTokenValidityDays) * 24 * 60 * 60;

	{
		std::unique_lock<std::shared_mutex> l(cs);

		// Nothing is kept for an account removed meanwhile: after a restart the token would sign in a new account of the same name.
		auto u = users.find(user->getUserName());
		if(u == users.end() || u->second != user) {
			return token;
		}

		// A client that logs in again and again doesn't keep every token it was ever given.
		std::vector<std::map<std::string, TokenInfo>::iterator> own;
		for(auto i = refreshTokens.begin(); i != refreshTokens.end(); ++i) {
			if(i->second.user == user) {
				own.push_back(i);
			}
		}
		if(own.size() >= maxRefreshTokensPerUser) {
			std::sort(own.begin(), own.end(), [](const auto& a, const auto& b) { return a->second.expiresOn < b->second.expiresOn; });
			for(size_t i = 0; i + maxRefreshTokensPerUser <= own.size(); ++i) {
				refreshTokens.erase(own[i]);
			}
		}

		refreshTokens[sha256Hex(token)] = TokenInfo { user, expires };
	}

	setDirty();
	return token;
}

// ---- Sessions ------------------------------------------------------------------------------------

SessionPtr WebUserManager::getSession(const std::string& token) const noexcept {
	std::shared_lock<std::shared_mutex> l(cs);
	auto i = sessionsByToken.find(token);
	return i == sessionsByToken.end() ? nullptr : i->second;
}

SessionPtr WebUserManager::getSession(LocalSessionId id) const noexcept {
	std::shared_lock<std::shared_mutex> l(cs);
	auto i = sessionsById.find(id);
	return i == sessionsById.end() ? nullptr : i->second;
}

SessionList WebUserManager::getSessions() const noexcept {
	SessionList ret;
	std::shared_lock<std::shared_mutex> l(cs);
	for(const auto& s: sessionsById) {
		ret.push_back(s.second);
	}
	return ret;
}

size_t WebUserManager::getUserSessionCount() const noexcept {
	std::shared_lock<std::shared_mutex> l(cs);
	return static_cast<size_t>(std::count_if(sessionsById.begin(), sessionsById.end(), [](const auto& s) {
		return s.second->getSessionType() != Session::TYPE_EXTENSION;
	}));
}

void WebUserManager::logout(const SessionPtr& session) {
	removeSession(session, SessionRemovalReason::LOGOUT);
}

void WebUserManager::removeSession(const SessionPtr& session, SessionRemovalReason reason) noexcept {
	{
		std::unique_lock<std::shared_mutex> l(cs);
		auto i = sessionsById.find(session->getId());
		if(i == sessionsById.end()) {
			// Removed already (a logout and a timeout at once).
			return;
		}

		sessionsById.erase(i);
		sessionsByToken.erase(session->getAuthToken());
	}

	session->getUser()->removeSession();
	fire(WebUserManagerListener::UserUpdated(), session->getUser());
	fire(WebUserManagerListener::SessionRemoved(), session, static_cast<int>(reason));
}

void WebUserManager::checkExpired(uint64_t tick, time_t now) noexcept {
	SessionList expired;
	bool tokensRemoved = false;
	{
		std::unique_lock<std::shared_mutex> l(cs);
		for(const auto& s: sessionsById) {
			if(s.second->isTimeout(tick)) {
				expired.push_back(s.second);
			}
		}

		for(auto i = refreshTokens.begin(); i != refreshTokens.end();) {
			if(i->second.expiresOn < now) {
				i = refreshTokens.erase(i);
				tokensRemoved = true;
			} else {
				++i;
			}
		}
	}

	if(tokensRemoved) {
		setDirty();
	}

	for(const auto& s: expired) {
		removeSession(s, SessionRemovalReason::TIMEOUT);
	}
}

void WebUserManager::removeAllSessions() noexcept {
	SessionList all;
	{
		std::unique_lock<std::shared_mutex> l(cs);
		for(const auto& s: sessionsById) {
			all.push_back(s.second);
		}
	}

	for(const auto& s: all) {
		removeSession(s, SessionRemovalReason::SHUTDOWN);
	}
}

// ---- Users ---------------------------------------------------------------------------------------

bool WebUserManager::hasUsers() const noexcept {
	std::shared_lock<std::shared_mutex> l(cs);
	return !users.empty();
}

bool WebUserManager::hasUser(const std::string& userName) const noexcept {
	std::shared_lock<std::shared_mutex> l(cs);
	return users.count(userName) > 0;
}

bool WebUserManager::addUser(const WebUserPtr& user) {
	{
		std::unique_lock<std::shared_mutex> l(cs);
		if(!users.emplace(user->getUserName(), user).second) {
			return false;
		}
	}

	setDirty();
	fire(WebUserManagerListener::UserAdded(), user);
	return true;
}

WebUserPtr WebUserManager::getUser(const std::string& userName) const noexcept {
	std::shared_lock<std::shared_mutex> l(cs);
	auto i = users.find(userName);
	return i == users.end() ? nullptr : i->second;
}

WebUserList WebUserManager::getUsers() const noexcept {
	WebUserList ret;
	std::shared_lock<std::shared_mutex> l(cs);
	for(const auto& u: users) {
		ret.push_back(u.second);
	}
	return ret;
}

void WebUserManager::removeRefreshTokens(const WebUserPtr& user) noexcept {
	{
		std::unique_lock<std::shared_mutex> l(cs);
		for(auto i = refreshTokens.begin(); i != refreshTokens.end();) {
			i = i->second.user == user ? refreshTokens.erase(i) : std::next(i);
		}
	}
	setDirty();
}

void WebUserManager::removeUserSessions(const WebUserPtr& user) noexcept {
	SessionList mine;
	{
		std::shared_lock<std::shared_mutex> l(cs);
		for(const auto& s: sessionsById) {
			if(s.second->getUser() == user) {
				mine.push_back(s.second);
			}
		}
	}

	for(const auto& s: mine) {
		removeSession(s, SessionRemovalReason::USER_CHANGED);
	}
}

void WebUserManager::updateUser(const WebUserPtr& user, bool removeSessions) {
	if(removeSessions) {
		removeRefreshTokens(user);
		removeUserSessions(user);
	}

	setDirty();
	fire(WebUserManagerListener::UserUpdated(), user);
}

bool WebUserManager::removeUser(const std::string& userName) {
	auto user = getUser(userName);
	if(!user) {
		return false;
	}

	// The account goes first: a login that is being checked right now then finds no account to attach to.
	{
		std::unique_lock<std::shared_mutex> l(cs);
		users.erase(userName);
	}

	removeRefreshTokens(user);
	removeUserSessions(user);

	setDirty();
	fire(WebUserManagerListener::UserRemoved(), user);
	return true;
}

}
}
