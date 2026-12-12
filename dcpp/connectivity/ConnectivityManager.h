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

#ifndef DCPLUSPLUS_DCPP_CONNECTIVITY_MANAGER_H
#define DCPLUSPLUS_DCPP_CONNECTIVITY_MANAGER_H

#include <dcpp/connectivity/WindowsFirewall.h>
#include <dcpp/core/thread/CriticalSection.h>
#include <dcpp/events/LogMessage.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/core/Singleton.h>
#include <dcpp/core/Speaker.h>
#include <dcpp/core/classes/tribool.h>

#include <string>
#include <thread>
#include <unordered_map>
#include <variant>

namespace dcpp {

using std::string;
using std::unordered_map;

class ConnectivityManagerListener {
public:
	virtual ~ConnectivityManagerListener() { }
	template<int I>	struct X { enum { TYPE = I }; };

	typedef X<0> Message;
	typedef X<1> Started;
	typedef X<2> Finished;
	typedef X<3> SettingChanged; // auto-detection has been enabled / disabled
	typedef X<4> FirewallChanged; // see ConnectivityManager::getFirewall

	virtual void on(Message, const string&) noexcept { }
	virtual void on(Started) noexcept { }
	virtual void on(Finished) noexcept { }
	virtual void on(SettingChanged) noexcept { }
	virtual void on(FirewallChanged) noexcept { }
};

class ConnectivityManager : public Singleton<ConnectivityManager>, public Speaker<ConnectivityManagerListener>
{
public:
	bool get(SettingsManager::BoolSetting setting) const;
	int get(SettingsManager::IntSetting setting) const;
	const string& get(SettingsManager::StrSetting setting) const;
	void set(SettingsManager::StrSetting setting, const string& str);

	void detectConnection();
	void setup(bool v4SettingsChanged, bool v6SettingsChanged);
	void editAutoSettings();
	bool ok() const { return autoDetected; }
	bool isRunning() const { return running; }
	const string& getStatus(bool v6) const;
	string getInformation() const;

	/** Whether Windows Firewall lets other users connect to DC++. */
	struct FirewallState {
		enum State {
			NOT_CHECKED, ///< not on Windows, or connectivity isn't set up yet
			NOT_NEEDED, ///< DC++ isn't in active mode
			CHECKING,
			CHECKED
		} state = NOT_CHECKED;
		bool fixing = false; ///< the elevated helper is running or about to
		WindowsFirewall::Verdict verdict;
	};

	FirewallState getFirewall() const;
	/** Checks Windows Firewall in the background, for the current connectivity settings. */
	void checkFirewall();
	/** Starts DC++ elevated to allow itself in Windows Firewall, then checks again.
	 * @param window parent of the consent prompt (HWND) */
	void allowInFirewall(void* window);

private:
	friend class Singleton<ConnectivityManager>;
	friend class MappingManager;
	
	ConnectivityManager();
	virtual ~ConnectivityManager();

	/** Utility funciton to launch detection for one IP version.
	 * @return Whether port mapping is needed. */
	bool detectConnection(bool v6);
	void startMapping(bool needsPortMapping4, bool needsPortMapping6);
	void mappingFinished();
	void mappingFinished(const string& mapperName, bool v6);
	void clearAutoSettings(bool v6, bool resetDefaults);
	void log(string&& message, tribool v6 = indeterminate, LogMessage::Severity severity = LogMessage::SEV_INFO);

	void startSocket();
	void listen();
	void disconnect();

	struct FirewallJob {
		bool v6 = false;
		string bindAddress;
		vector<WindowsFirewall::Endpoint> endpoints;
		bool fix = false;
		void* fixWindow = nullptr;
		uint64_t generation = 0;
	};

	/** The endpoints that other users connect to; none when DC++ isn't in active mode. */
	FirewallJob firewallSettings() const;
	void startFirewallJob(FirewallJob&& job);
	void runFirewallJobs();
	void firewallChecked(const FirewallJob& job, const WindowsFirewall::Verdict& verdict, int fixResult);

	bool autoDetected;
	bool running;

	string statusV4;
	string statusV6;

	/* contains auto-detected settings. they are stored separately from manual connectivity
	settings (stored in SettingsManager) in case the user wants to keep the manually set ones for
	future use. */
	unordered_map<int, std::variant<bool, int, string>> autoSettings;

	mutable CriticalSection cs;

	FirewallState firewall;
	FirewallJob firewallJob; ///< the latest settings to check
	bool firewallPending = false; ///< firewallJob waits for the worker
	uint64_t firewallGeneration = 0; ///< of the latest request; older results are dropped
	bool firewallBusy = false; ///< the worker is running
	bool firewallFixRunning = false; ///< the worker runs the elevated helper
	WindowsFirewall::Verdict firewallLogged; ///< the verdict that the system log reported last
	std::thread firewallWorker;
	mutable CriticalSection firewallCs;
};

#define CONNSETTING(k) ConnectivityManager::getInstance()->get(SettingsManager::k)
#define CONNSTATE(k) CONNSETTING(k) != SettingsManager::INCOMING_DISABLED

} // namespace dcpp

#endif // !defined(CONNECTIVITY_MANAGER_H)
