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

#ifndef DCPLUSPLUS_DCPP_WINDOWS_FIREWALL_H
#define DCPLUSPLUS_DCPP_WINDOWS_FIREWALL_H

#include <cstdint>
#include <string>
#include <vector>

namespace dcpp {

using std::string;
using std::vector;

/** Tells whether Windows Firewall lets other users connect to DC++, and allows DC++ in it.
 *
 * Reading the firewall needs no administrator rights; changing it does, so the changes are made
 * by a copy of DC++ started elevated with /firewall-allow (by the Connectivity settings page or
 * by the installer) or /firewall-remove (by the uninstaller). DC++ is only ever allowed on
 * private and domain networks. */
class WindowsFirewall {
public:
	/** Values of NET_FW_PROFILE_TYPE2. */
	enum Profile {
		PROFILE_DOMAIN = 1,
		PROFILE_PRIVATE = 2,
		PROFILE_PUBLIC = 4,
		PROFILE_ALL = 0x7fffffff
	};

	/** The profiles that allowProgram allows DC++ on. */
	static constexpr long ALLOWED_PROFILES = PROFILE_DOMAIN | PROFILE_PRIVATE;

	/** Values of NET_FW_IP_PROTOCOL. */
	enum Protocol {
		PROTOCOL_TCP = 6,
		PROTOCOL_UDP = 17,
		PROTOCOL_ANY = 256
	};

	/** The name and group of the rule that allowProgram adds. */
	static const string RULE_NAME;
	static const string RULE_GROUP;

	/** An inbound rule. */
	struct Rule {
		string name;
		string group;
		bool enabled = true;
		bool allow = true;
		long profiles = PROFILE_ALL;
		int protocol = PROTOCOL_ANY;
		string program; ///< normalized with normalizeProgram; empty for every program
		string service; ///< set when the rule is for services only
		string package; ///< set when the rule is for an app container package
		string localPorts = "*";
		string remoteAddresses = "*";
		bool secure = false; ///< the connection must be authenticated with IPsec
	};

	struct ProfileState {
		bool enabled = true;
		bool blockAllInbound = false;
		bool defaultInboundAllow = false;
	};

	/** Values of NET_FW_MODIFY_STATE. */
	enum ModifyState {
		MODIFY_OK = 0,
		MODIFY_GROUP_POLICY = 1, ///< group policy overrides the local rules
		MODIFY_INBOUND_BLOCKED = 2 ///< inbound rules don't apply, all inbound traffic is blocked
	};

	struct Policy {
		bool read = false;
		string error; ///< why the policy could not be read

		ProfileState domain;
		ProfileState privateNetwork;
		ProfileState publicNetwork;
		long currentProfiles = 0;
		int modifyState = MODIFY_OK;
		vector<Rule> rules; ///< inbound rules only
		string otherFirewall; ///< names of the firewall products registered with Windows

		const ProfileState& state(int profile) const;
		ProfileState& state(int profile);
	};

	/** The network that other users connect to DC++ through. */
	struct Network {
		int profile = 0;
		string name;
	};

	struct Endpoint {
		int protocol;
		uint16_t port;

		bool operator==(const Endpoint& other) const { return protocol == other.protocol && port == other.port; }
	};

	enum Status {
		STATUS_UNKNOWN, ///< the firewall could not be read
		STATUS_ALLOWED, ///< other users can reach every endpoint
		STATUS_OFF, ///< Windows Firewall is off on this network
		STATUS_OTHER_FIREWALL, ///< Windows Firewall is off and another firewall is registered
		STATUS_BLOCK_ALL, ///< "Block all incoming connections" is on
		STATUS_BLOCKED, ///< rules block DC++ or its ports
		STATUS_NOT_ALLOWED, ///< no rule allows DC++ or its ports
		STATUS_PUBLIC ///< the network is public and nothing allows DC++ on it
	};

	struct Verdict {
		Status status = STATUS_UNKNOWN;
		Network network;
		vector<Endpoint> closed; ///< the endpoints that other users can't reach
		vector<string> blockRules; ///< the names of the rules that block them
		string otherFirewall;
		string error;
		bool managed = false; ///< group policy decides which rules apply
		bool canFix = false; ///< allowProgram would open every endpoint

		bool problem() const;
		bool operator==(const Verdict& other) const;
		bool operator!=(const Verdict& other) const { return !(*this == other); }
	};

	/** What allowProgram does to an inbound rule. */
	enum Action {
		ACTION_KEEP,
		ACTION_REMOVE, ///< an earlier rule of ours, replaced by a new one
		ACTION_NARROW, ///< a block rule for DC++ that is kept for public networks only
		ACTION_DISABLE ///< a block rule for DC++ that applied to private or domain networks only
	};

	/** Lowercase, with backslashes; the firewall compares program paths without case. */
	static string normalizeProgram(const string& path);
	/** Whether a LocalPorts value ("*", "80", "80,443", "1000-2000") includes the port. */
	static bool portMatches(const string& ports, uint16_t port);

	static Verdict evaluate(const Policy& policy, const Network& network, const string& program,
		const vector<Endpoint>& endpoints);

	static Action allowAction(const Rule& rule, const string& program);
	/** The profiles that a narrowed block rule keeps. */
	static long narrowedProfiles(long profiles);
	static Rule ownRule(const string& program);
	/** The inbound rules as allowProgram leaves them. */
	static vector<Rule> afterAllow(const vector<Rule>& rules, const string& program);

	/** The network for profiles when the adapter's own network can't be found: the most
	 * trusted one, since virtual adapters are usually on unidentified public networks. */
	static int likelyProfile(long currentProfiles);

	static string describe(const Verdict& verdict);
	static string describeEndpoints(const vector<Endpoint>& endpoints);
	static string profileName(int profile);

private:
	/** evaluate, without canFix. */
	static Verdict check(const Policy& policy, const Network& network, const string& program,
		const vector<Endpoint>& endpoints);

public:
	// Windows parts; on other systems, read reports an error and the changes fail.

	/** Initializes COM for the calling thread for the lifetime of the object. */
	class ComScope {
	public:
		ComScope();
		~ComScope();
		ComScope(const ComScope&) = delete;
		ComScope& operator=(const ComScope&) = delete;
	private:
		bool initialized;
	};

	/** Exit codes of the helper started with /firewall-allow or /firewall-remove. */
	enum HelperResult {
		HELPER_OK = 0,
		HELPER_FAILED = 2,
		HELPER_ACCESS_DENIED = 3,
		HELPER_CANCELED = -1, ///< administrator permission was not given
		HELPER_NOT_STARTED = -2
	};

	static Policy read();
	/** The network that connections to bindAddress, or through the default route, arrive on;
	 * its profile is 0 when it can't be found. */
	static Network incomingNetwork(bool v6, const string& bindAddress);

	/** Adds the rule that allows program on private and domain networks, and keeps the block
	 * rules that name program for public networks only. Needs administrator rights.
	 * @return an HRESULT */
	static long allowProgram(const string& program);
	/** Removes the rules that allowProgram added for program. Needs administrator rights.
	 * @return an HRESULT */
	static long removeProgram(const string& program);
	static int helperResult(long hr);

	/** The full path of the running program, not normalized. */
	static string currentProgram();
	/** Runs this program elevated with the argument and waits for it.
	 * @param window parent of the consent prompt (HWND)
	 * @return a HelperResult, or the exit code of the helper */
	static int runElevated(void* window, const string& argument);
};

} // namespace dcpp

#endif // !defined(DCPLUSPLUS_DCPP_WINDOWS_FIREWALL_H)
