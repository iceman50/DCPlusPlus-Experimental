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

#include "stdinc.h"
#include <dcpp/connectivity/ConnectivityManager.h>

#include <dcpp/hub/ClientManager.h>
#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/core/header/debug.h>
#include <dcpp/core/header/format.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/connectivity/MappingManager.h>
#include <dcpp/search/SearchManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/core/version.h>

namespace dcpp {

ConnectivityManager::ConnectivityManager() :
autoDetected(false),
running(false)
{
}

ConnectivityManager::~ConnectivityManager() {
	if(firewallWorker.joinable()) {
		firewallWorker.join();
	}
}

bool ConnectivityManager::get(SettingsManager::BoolSetting setting) const {
	if(SETTING(AUTO_DETECT_CONNECTION)) {
		Lock l(cs);
		auto i = autoSettings.find(setting);
		if(i != autoSettings.end()) {
			return std::get<bool>(i->second);
		}
	}
	return SettingsManager::getInstance()->get(setting);
}

int ConnectivityManager::get(SettingsManager::IntSetting setting) const {
	if(SETTING(AUTO_DETECT_CONNECTION)) {
		Lock l(cs);
		auto i = autoSettings.find(setting);
		if(i != autoSettings.end()) {
			return std::get<int>(i->second);
		}
	}
	return SettingsManager::getInstance()->get(setting);
}

const string& ConnectivityManager::get(SettingsManager::StrSetting setting) const {
	if(SETTING(AUTO_DETECT_CONNECTION)) {
		Lock l(cs);
		auto i = autoSettings.find(setting);
		if(i != autoSettings.end()) {
			return std::get<string>(i->second);
		}
	}
	return SettingsManager::getInstance()->get(setting);
}

void ConnectivityManager::set(SettingsManager::StrSetting setting, const string& str) {
	if(SETTING(AUTO_DETECT_CONNECTION)) {
		Lock l(cs);
		autoSettings[setting] = str;
	} else {
		SettingsManager::getInstance()->set(setting, str);
	}
}

void ConnectivityManager::clearAutoSettings(bool v6, bool resetDefaults) {
	int settings6[] = { SettingsManager::EXTERNAL_IP6, SettingsManager::BIND_ADDRESS6, 
		SettingsManager::NO_IP_OVERRIDE6, SettingsManager::INCOMING_CONNECTIONS6, 
		SettingsManager::BROAD_DETECTION6 };

	int settings4[] = { SettingsManager::EXTERNAL_IP, SettingsManager::NO_IP_OVERRIDE,
		SettingsManager::BIND_ADDRESS, SettingsManager::INCOMING_CONNECTIONS,
		SettingsManager::BROAD_DETECTION };

	int portSettings[] = { SettingsManager::TCP_PORT, SettingsManager::UDP_PORT,
		SettingsManager::TLS_PORT };


	Lock l(cs);

	//erase the old settings first
	for(const auto setting: v6 ? settings6 : settings4) {
		autoSettings.erase(setting);
	}
	for(const auto setting: portSettings) {
		autoSettings.erase(setting);
	}

	if (resetDefaults) {
		for(const auto setting: v6 ? settings6 : settings4) {
			if(setting >= SettingsManager::STR_FIRST && setting < SettingsManager::STR_LAST) {
				autoSettings[setting] = SettingsManager::getInstance()->getDefault(static_cast<SettingsManager::StrSetting>(setting));
			} else if(setting >= SettingsManager::INT_FIRST && setting < SettingsManager::INT_LAST) {
				autoSettings[setting] = SettingsManager::getInstance()->getDefault(static_cast<SettingsManager::IntSetting>(setting));
			} else if(setting >= SettingsManager::BOOL_FIRST && setting < SettingsManager::BOOL_LAST) {
				autoSettings[setting] = SettingsManager::getInstance()->getDefault(static_cast<SettingsManager::BoolSetting>(setting));
			} else {
				dcassert(0);
			}
		}

		for(const auto setting: portSettings)
			autoSettings[setting] = SettingsManager::getInstance()->getDefault(static_cast<SettingsManager::IntSetting>(setting));
	}
}

void ConnectivityManager::detectConnection() {
	if(running)
		return;
	running = true;

	MappingManager::getInstance()->close();
	disconnect();

	fire(ConnectivityManagerListener::Started());

	autoDetected = true;

	auto needsPortMapping4 = detectConnection(false);
	auto needsPortMapping6 = detectConnection(true);
	if(needsPortMapping4 || needsPortMapping6) {
		startMapping(needsPortMapping4, needsPortMapping6);
	} else {
		fire(ConnectivityManagerListener::Finished());
		checkFirewall();
	}
}

bool ConnectivityManager::detectConnection(bool v6) {
	(v6 ? statusV6 : statusV4).clear();

	// restore auto settings to their default value.
	clearAutoSettings(v6, true);

	const auto incomingConnSetting = v6 ? SettingsManager::INCOMING_CONNECTIONS6 : SettingsManager::INCOMING_CONNECTIONS;
	const tribool logType = v6 ? true : false;

	log(_("Determining the best connectivity settings..."), logType);

	if(!v6) {
		/** @todo the following is only run once, during ipv4 connectivity detection. think of a
		 * less hacky way. */
		try {
			listen();
		} catch(const Exception& e) {
			{
				Lock l(cs);
				autoSettings[SettingsManager::INCOMING_CONNECTIONS] = SettingsManager::INCOMING_PASSIVE;
				autoSettings[SettingsManager::INCOMING_CONNECTIONS6] = SettingsManager::INCOMING_PASSIVE;
			}
			autoDetected = false;
			log(str(F_("Unable to open %1% port(s); connectivity settings must be configured manually") % e.getError()),
				indeterminate, LogMessage::SEV_ERROR);
			return false;
		}
	}

	auto ip = Util::getLocalIp(v6);

	if(Util::isPublicIp(ip, v6)) {
		{
			Lock l(cs);
			autoSettings[incomingConnSetting] = SettingsManager::INCOMING_ACTIVE;
		}
		log(_("Public IP address detected, selecting active mode with direct connection"), logType);
		return false;
	}

	// IPv6 port mapping isn't supported here. Without a public address there is
	// no endpoint that hubs or HBRI validators can connect to.
	if(v6) {
		{
			Lock l(cs);
			autoSettings[incomingConnSetting] = SettingsManager::INCOMING_DISABLED;
		}
		log(_("No public IPv6 address was found; disabling connectivity"), logType);
		return false;
	}

	{
		Lock l(cs);
		autoSettings[incomingConnSetting] = SettingsManager::INCOMING_ACTIVE_UPNP;
	}
	log(_("Local network with possible NAT detected, trying to map the ports..."), logType);
	return true;
}

void ConnectivityManager::setup(bool v4SettingsChanged, bool v6SettingsChanged) {
	if(SETTING(AUTO_DETECT_CONNECTION)) {
		if(!autoDetected) {
			detectConnection();
		}
	} else {
		if(autoDetected) {
			Lock l(cs);
			autoSettings.clear();
		}
		auto settingsChanged = v4SettingsChanged || v6SettingsChanged;
		if(autoDetected || settingsChanged) {
			if(v4SettingsChanged || (SETTING(INCOMING_CONNECTIONS) != SettingsManager::INCOMING_ACTIVE_UPNP)) {
				MappingManager::getInstance()->close(false);
			}
			if(v6SettingsChanged || (SETTING(INCOMING_CONNECTIONS6) != SettingsManager::INCOMING_ACTIVE_UPNP)) {
				MappingManager::getInstance()->close(true);
			}
			startSocket();
		} else if(!running) {
			// find out whether previous mappings had failed, to try them again.
			startMapping(
				SETTING(INCOMING_CONNECTIONS) == SettingsManager::INCOMING_ACTIVE_UPNP,
				SETTING(INCOMING_CONNECTIONS6) == SettingsManager::INCOMING_ACTIVE_UPNP);
		}
	}
}

void ConnectivityManager::editAutoSettings() {
	SettingsManager::getInstance()->set(SettingsManager::AUTO_DETECT_CONNECTION, false);

	auto sm = SettingsManager::getInstance();
	for(auto& i: autoSettings) {
		if(i.first >= SettingsManager::STR_FIRST && i.first < SettingsManager::STR_LAST) {
			sm->set(static_cast<SettingsManager::StrSetting>(i.first), std::get<string>(i.second));
		} else if(i.first >= SettingsManager::INT_FIRST && i.first < SettingsManager::INT_LAST) {
			sm->set(static_cast<SettingsManager::IntSetting>(i.first), std::get<int>(i.second));
		} else if(i.first >= SettingsManager::BOOL_FIRST && i.first < SettingsManager::BOOL_LAST) {
			sm->set(static_cast<SettingsManager::BoolSetting>(i.first), std::get<bool>(i.second));
		} else {
			dcassert(0);
		}
	}
	autoSettings.clear();

	fire(ConnectivityManagerListener::SettingChanged());
}

string ConnectivityManager::getInformation() const {
	if(running) {
		return _("Connectivity settings are being configured; try again later");
	}

	string autoStatus = ok() ? str(F_(
		"enabled\n"
		"\tIPv4 detection: %1%\n"
		"\tIPv6 detection: %2%") % getStatus(false) % getStatus(true)) : _("disabled");

	auto getMode = [&](bool v6) -> string { 
		switch(v6 ? CONNSETTING(INCOMING_CONNECTIONS6) : CONNSETTING(INCOMING_CONNECTIONS)) {
		case SettingsManager::INCOMING_ACTIVE: return _("Active mode");
		case SettingsManager::INCOMING_ACTIVE_UPNP: return str(F_(
			"Active mode behind a router that %1% can configure; port mapping status: %2%") %
				APPNAME % MappingManager::getInstance()->getStatus(v6));
		case SettingsManager::INCOMING_PASSIVE: return _("Passive mode");
		default: return _("Disabled");
		}
	};

	auto field = [](const string& s) { return s.empty() ? _("undefined") : s; };

	return str(F_(
		"Connectivity information:\n\n"
		"Automatic connectivity setup is: %1%\n\n"
		"\tIPv4: %2%\n"
		"\tIPv6: %3%\n"
		"\tExternal IP (v4): %4%\n"
		"\tExternal IP (v6): %5%\n"
		"\tBound interface (v4): %6%\n"
		"\tBound interface (v6): %7%\n"
		"\tTransfer port: %8%\n"
		"\tEncrypted transfer port: %9%\n"
		"\tSearch port: %10%") % autoStatus % getMode(false) % getMode(true) %
		field(CONNSETTING(EXTERNAL_IP)) % field(CONNSETTING(EXTERNAL_IP6)) %
		field(CONNSETTING(BIND_ADDRESS)) % field(CONNSETTING(BIND_ADDRESS6)) %
		field(ConnectionManager::getInstance()->getPort()) % field(ConnectionManager::getInstance()->getSecurePort()) %
		field(SearchManager::getInstance()->getPort()));
}

void ConnectivityManager::startMapping(bool needsPortMapping4, bool needsPortMapping6) {
	if(!needsPortMapping4 && !needsPortMapping6) { running = false; return; }
	running = true;
	if(!MappingManager::getInstance()->open(needsPortMapping4, needsPortMapping6)) {
		running = false;
	}
}

// called when port mapping for both IPv6 & IPv4 is done.
void ConnectivityManager::mappingFinished() {
	if(SETTING(AUTO_DETECT_CONNECTION))
		fire(ConnectivityManagerListener::Finished());
	running = false;
	checkFirewall();
}

// called once per IP version.
void ConnectivityManager::mappingFinished(const string& mapperName, bool v6) {
	if(SETTING(AUTO_DETECT_CONNECTION) && mapperName.empty()) {
		{
			Lock l(cs);
			autoSettings[v6 ? SettingsManager::INCOMING_CONNECTIONS6 : SettingsManager::INCOMING_CONNECTIONS] = SettingsManager::INCOMING_PASSIVE;
		}
		log(_("Active mode could not be achieved; a manual configuration is recommended for better connectivity"),
			v6 ? true : false, LogMessage::SEV_WARNING);
	} else {
		SettingsManager::getInstance()->set(v6 ? SettingsManager::MAPPER6 : SettingsManager::MAPPER, mapperName);
	}
}

void ConnectivityManager::log(string&& message, tribool v6, LogMessage::Severity severity) {
	if(SETTING(AUTO_DETECT_CONNECTION) && !indeterminate(v6)) {
		auto& status = v6 ? statusV6 : statusV4;
		status = move(message);
		string proto = v6 ? "IPv6" : "IPv4";

		LogManager::getInstance()->message(str(F_("Connectivity (%1%): %2%") % proto % status), severity, _("Connectivity"));
		fire(ConnectivityManagerListener::Message(), str(F_("%1%: %2%") % proto % status));

	} else {
		LogManager::getInstance()->message(message, severity, _("Connectivity"));
	}
}

const string& ConnectivityManager::getStatus(bool v6) const { 
	return v6 ? statusV6 : statusV4; 
}

void ConnectivityManager::startSocket() {
	autoDetected = false;

	disconnect();

	if(ClientManager::getInstance()->isActive()) {
		listen();

		// must be done after listen calls; otherwise ports won't be set
		if(!running) {
			startMapping(
				SETTING(INCOMING_CONNECTIONS) == SettingsManager::INCOMING_ACTIVE_UPNP,
				SETTING(INCOMING_CONNECTIONS6) == SettingsManager::INCOMING_ACTIVE_UPNP);
		}
	}

	// with port mapping, mappingFinished checks once the ports are mapped.
	if(!running) {
		checkFirewall();
	}
}

void ConnectivityManager::listen() {
	try {
		ConnectionManager::getInstance()->listen();
	} catch(const Exception&) {
		throw Exception(_("Transfer (TCP)"));
	}

	try {
		SearchManager::getInstance()->listen();
	} catch(const Exception&) {
		throw Exception(_("Search (UDP)"));
	}
}

void ConnectivityManager::disconnect() {
	SearchManager::getInstance()->disconnect();
	ConnectionManager::getInstance()->disconnect();
}

ConnectivityManager::FirewallState ConnectivityManager::getFirewall() const {
	Lock l(firewallCs);
	auto ret = firewall;
	ret.fixing = firewallFixRunning || (firewallPending && firewallJob.fix);
	return ret;
}

ConnectivityManager::FirewallJob ConnectivityManager::firewallSettings() const {
	FirewallJob job;

	auto active = [](int mode) {
		return mode == SettingsManager::INCOMING_ACTIVE || mode == SettingsManager::INCOMING_ACTIVE_UPNP;
	};
	const auto v4 = active(CONNSETTING(INCOMING_CONNECTIONS));
	const auto v6 = active(CONNSETTING(INCOMING_CONNECTIONS6));
	if(!v4 && !v6) {
		return job;
	}

	job.v6 = !v4;
	job.bindAddress = v4 ? CONNSETTING(BIND_ADDRESS) : CONNSETTING(BIND_ADDRESS6);

	auto add = [&job](int protocol, const string& port) {
		const auto number = Util::toInt(port);
		if(number <= 0 || number > 65535) {
			return;
		}
		const WindowsFirewall::Endpoint endpoint { protocol, static_cast<uint16_t>(number) };
		if(std::find(job.endpoints.begin(), job.endpoints.end(), endpoint) == job.endpoints.end()) {
			job.endpoints.push_back(endpoint);
		}
	};
	add(WindowsFirewall::PROTOCOL_TCP, ConnectionManager::getInstance()->getPort());
	add(WindowsFirewall::PROTOCOL_TCP, ConnectionManager::getInstance()->getSecurePort());
	add(WindowsFirewall::PROTOCOL_UDP, SearchManager::getInstance()->getPort());
	return job;
}

void ConnectivityManager::checkFirewall() {
#ifdef _WIN32
	auto job = firewallSettings();
	if(!job.endpoints.empty()) {
		startFirewallJob(std::move(job));
		return;
	}

	{
		Lock l(firewallCs);
		++firewallGeneration;
		firewallPending = false;
		firewall.state = FirewallState::NOT_NEEDED;
		firewall.verdict = WindowsFirewall::Verdict();
		firewallLogged = WindowsFirewall::Verdict();
	}
	fire(ConnectivityManagerListener::FirewallChanged());
#endif
}

void ConnectivityManager::allowInFirewall(void* window) {
#ifdef _WIN32
	auto job = firewallSettings();
	if(job.endpoints.empty()) {
		return;
	}
	job.fix = true;
	job.fixWindow = window;
	startFirewallJob(std::move(job));
#else
	(void)window;
#endif
}

void ConnectivityManager::startFirewallJob(FirewallJob&& job) {
	{
		Lock l(firewallCs);
		// a newer check doesn't cancel an allow request that hasn't started yet.
		if(firewallPending && firewallJob.fix && !job.fix) {
			job.fix = true;
			job.fixWindow = firewallJob.fixWindow;
		}
		job.generation = ++firewallGeneration;
		firewallJob = std::move(job);
		firewallPending = true;

		firewall.state = FirewallState::CHECKING;

		if(!firewallBusy) {
			firewallBusy = true;
			// a finished worker only has to exit.
			if(firewallWorker.joinable()) {
				firewallWorker.join();
			}
			firewallWorker = std::thread([this] { runFirewallJobs(); });
		}
	}
	fire(ConnectivityManagerListener::FirewallChanged());
}

void ConnectivityManager::runFirewallJobs() {
	WindowsFirewall::ComScope com;
	const auto program = WindowsFirewall::normalizeProgram(WindowsFirewall::currentProgram());

	for(;;) {
		FirewallJob job;
		{
			Lock l(firewallCs);
			if(!firewallPending) {
				firewallBusy = false;
				return;
			}
			job = std::move(firewallJob);
			firewallJob = FirewallJob();
			firewallPending = false;
			firewallFixRunning = job.fix;
		}

		const auto fixResult = job.fix ? WindowsFirewall::runElevated(job.fixWindow, "/firewall-allow") : 0;
		const auto policy = WindowsFirewall::read();
		const auto network = WindowsFirewall::incomingNetwork(job.v6, job.bindAddress);
		firewallChecked(job, WindowsFirewall::evaluate(policy, network, program, job.endpoints), fixResult);
	}
}

void ConnectivityManager::firewallChecked(const FirewallJob& job, const WindowsFirewall::Verdict& verdict, int fixResult) {
	if(job.fix) {
		switch(fixResult) {
		case WindowsFirewall::HELPER_OK:
			log(_("Allowed DC++ in Windows Firewall on private and domain networks"));
			break;
		case WindowsFirewall::HELPER_CANCELED:
			log(_("Windows Firewall was not changed; administrator permission was not given"));
			break;
		case WindowsFirewall::HELPER_ACCESS_DENIED:
			log(_("Windows Firewall could not be changed: access denied"), indeterminate, LogMessage::SEV_ERROR);
			break;
		case WindowsFirewall::HELPER_NOT_STARTED:
			log(_("Windows Firewall could not be changed: DC++ could not be started with administrator permission"),
				indeterminate, LogMessage::SEV_ERROR);
			break;
		default:
			log(str(F_("Windows Firewall could not be changed (error %1%)") % fixResult), indeterminate, LogMessage::SEV_ERROR);
			break;
		}
	}

	string message;
	auto severity = LogMessage::SEV_INFO;
	{
		Lock l(firewallCs);
		firewallFixRunning = false;

		if(job.generation == firewallGeneration) {
			firewall.state = FirewallState::CHECKED;
			firewall.verdict = verdict;

			// report each change once; that the firewall allows DC++ or is off, only after a problem or the allow button.
			const auto quiet = (verdict.status == WindowsFirewall::STATUS_ALLOWED || verdict.status == WindowsFirewall::STATUS_OFF) &&
				!firewallLogged.problem() && !job.fix;
			if(verdict != firewallLogged && !quiet) {
				message = WindowsFirewall::describe(verdict);
				if(verdict.problem()) {
					severity = LogMessage::SEV_WARNING;
					if(verdict.canFix) {
						message += ' ';
						message += _("To allow it, press \"Allow DC++ in Windows Firewall\" in Settings > Connectivity.");
					}
				}
			}
			firewallLogged = verdict;
		}
	}

	if(!message.empty()) {
		log(std::move(message), indeterminate, severity);
	}
	fire(ConnectivityManagerListener::FirewallChanged());
}

} // namespace dcpp
