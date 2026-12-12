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
#include <dcpp/connectivity/WindowsFirewall.h>

#include <dcpp/core/header/format.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>

#include <algorithm>
#include <cstdio>

#ifdef _WIN32
#include <dcpp/core/header/w.h>
#include <iphlpapi.h>
#include <netfw.h>
#include <netlistmgr.h>
#include <shellapi.h>
#endif

namespace dcpp {

const string WindowsFirewall::RULE_NAME = "DC++ Experimental";
const string WindowsFirewall::RULE_GROUP = "DC++ Experimental";

const WindowsFirewall::ProfileState& WindowsFirewall::Policy::state(int profile) const {
	switch(profile) {
	case PROFILE_DOMAIN: return domain;
	case PROFILE_PRIVATE: return privateNetwork;
	default: return publicNetwork;
	}
}

WindowsFirewall::ProfileState& WindowsFirewall::Policy::state(int profile) {
	return const_cast<ProfileState&>(static_cast<const Policy&>(*this).state(profile));
}

bool WindowsFirewall::Verdict::problem() const {
	switch(status) {
	case STATUS_BLOCK_ALL:
	case STATUS_BLOCKED:
	case STATUS_NOT_ALLOWED:
	case STATUS_PUBLIC:
		return true;
	default:
		return false;
	}
}

bool WindowsFirewall::Verdict::operator==(const Verdict& other) const {
	return status == other.status && network.profile == other.network.profile &&
		network.name == other.network.name && closed == other.closed &&
		blockRules == other.blockRules && otherFirewall == other.otherFirewall &&
		error == other.error && managed == other.managed && canFix == other.canFix;
}

string WindowsFirewall::normalizeProgram(const string& path) {
	auto ret = Text::toLower(path);
	std::replace(ret.begin(), ret.end(), '/', '\\');
	return ret;
}

namespace {

string trimmed(const string& s) {
	const auto first = s.find_first_not_of(" \t");
	if(first == string::npos) {
		return string();
	}
	return s.substr(first, s.find_last_not_of(" \t") - first + 1);
}

bool parsePort(const string& s, unsigned& port) {
	if(s.empty() || s.size() > 5 || s.find_first_not_of("0123456789") != string::npos) {
		return false;
	}
	port = static_cast<unsigned>(std::stoul(s));
	return port <= 65535;
}

} // namespace

bool WindowsFirewall::portMatches(const string& ports, uint16_t port) {
	string::size_type start = 0;
	while(start <= ports.size()) {
		auto end = ports.find(',', start);
		if(end == string::npos) {
			end = ports.size();
		}

		const auto item = trimmed(ports.substr(start, end - start));
		if(item == "*") {
			return true;
		}

		// Keywords such as RPC-EPMap or IPHTTPS name system ports; they never match DC++.
		const auto dash = item.find('-');
		unsigned first, last;
		if(dash == string::npos) {
			if(parsePort(item, first) && first == port) {
				return true;
			}
		} else if(parsePort(trimmed(item.substr(0, dash)), first) && parsePort(trimmed(item.substr(dash + 1)), last)) {
			if(first <= port && port <= last) {
				return true;
			}
		}

		start = end + 1;
	}
	return false;
}

namespace {

bool applies(const WindowsFirewall::Rule& rule, int profile, const string& program, const WindowsFirewall::Endpoint& endpoint) {
	if(!rule.enabled || !(rule.profiles & profile)) {
		return false;
	}
	if(!rule.program.empty() && rule.program != program) {
		return false;
	}
	if(!rule.service.empty() || !rule.package.empty()) {
		return false;
	}
	// A rule for some remote addresses only neither opens DC++ to everyone nor closes it.
	if(rule.remoteAddresses != "*") {
		return false;
	}
	if(rule.protocol == WindowsFirewall::PROTOCOL_ANY) {
		return true;
	}
	return rule.protocol == endpoint.protocol && WindowsFirewall::portMatches(rule.localPorts, endpoint.port);
}

} // namespace

int WindowsFirewall::likelyProfile(long currentProfiles) {
	if(currentProfiles & PROFILE_DOMAIN) {
		return PROFILE_DOMAIN;
	}
	if(currentProfiles & PROFILE_PRIVATE) {
		return PROFILE_PRIVATE;
	}
	return PROFILE_PUBLIC;
}

WindowsFirewall::Verdict WindowsFirewall::evaluate(const Policy& policy, const Network& network, const string& program,
	const vector<Endpoint>& endpoints)
{
	auto verdict = check(policy, network, program, endpoints);

	// Rules that group policy ignores would change nothing; DC++ is never allowed on public networks.
	if(verdict.problem() && verdict.status != STATUS_BLOCK_ALL && !verdict.managed && verdict.network.profile != PROFILE_PUBLIC) {
		auto fixed = policy;
		fixed.rules = afterAllow(policy.rules, program);
		verdict.canFix = check(fixed, verdict.network, program, endpoints).status == STATUS_ALLOWED;
	}

	return verdict;
}

WindowsFirewall::Verdict WindowsFirewall::check(const Policy& policy, const Network& network, const string& program,
	const vector<Endpoint>& endpoints)
{
	Verdict verdict;
	verdict.network = network;

	if(!policy.read) {
		verdict.status = STATUS_UNKNOWN;
		verdict.error = policy.error;
		return verdict;
	}

	const auto profile = network.profile ? network.profile : likelyProfile(policy.currentProfiles);
	verdict.network.profile = profile;

	const auto& state = policy.state(profile);
	if(!state.enabled) {
		verdict.otherFirewall = policy.otherFirewall;
		verdict.status = verdict.otherFirewall.empty() ? STATUS_OFF : STATUS_OTHER_FIREWALL;
		return verdict;
	}

	verdict.managed = policy.modifyState == MODIFY_GROUP_POLICY;

	if(state.blockAllInbound || policy.modifyState == MODIFY_INBOUND_BLOCKED) {
		verdict.status = STATUS_BLOCK_ALL;
		verdict.closed = endpoints;
		return verdict;
	}

	// Block rules win over allow rules.
	bool blocked = false;
	for(const auto& endpoint: endpoints) {
		bool endpointBlocked = false;
		bool endpointAllowed = state.defaultInboundAllow;
		for(const auto& rule: policy.rules) {
			if(!applies(rule, profile, program, endpoint)) {
				continue;
			}
			if(!rule.allow) {
				endpointBlocked = true;
				if(std::find(verdict.blockRules.begin(), verdict.blockRules.end(), rule.name) == verdict.blockRules.end()) {
					verdict.blockRules.push_back(rule.name);
				}
			} else if(!rule.secure) {
				endpointAllowed = true;
			}
		}

		if(endpointBlocked || !endpointAllowed) {
			verdict.closed.push_back(endpoint);
		}
		blocked = blocked || endpointBlocked;
	}

	if(verdict.closed.empty()) {
		verdict.status = STATUS_ALLOWED;
		return verdict;
	}

	verdict.status = profile == PROFILE_PUBLIC ? STATUS_PUBLIC : blocked ? STATUS_BLOCKED : STATUS_NOT_ALLOWED;
	return verdict;
}

WindowsFirewall::Action WindowsFirewall::allowAction(const Rule& rule, const string& program) {
	if(rule.program.empty() || rule.program != program) {
		return ACTION_KEEP;
	}

	if(rule.group == RULE_GROUP) {
		return ACTION_REMOVE;
	}

	if(!rule.enabled || rule.allow || !(rule.profiles & ALLOWED_PROFILES)) {
		return ACTION_KEEP;
	}

	// Only rules that block the whole program, as Windows makes them when its security alert is
	// canceled; narrower rules were written on purpose.
	if(rule.localPorts != "*" || rule.remoteAddresses != "*" || !rule.service.empty() || !rule.package.empty()) {
		return ACTION_KEEP;
	}

	return narrowedProfiles(rule.profiles) ? ACTION_NARROW : ACTION_DISABLE;
}

long WindowsFirewall::narrowedProfiles(long profiles) {
	return (profiles & PROFILE_PUBLIC) ? PROFILE_PUBLIC : 0;
}

WindowsFirewall::Rule WindowsFirewall::ownRule(const string& program) {
	Rule rule;
	rule.name = RULE_NAME;
	rule.group = RULE_GROUP;
	rule.enabled = true;
	rule.allow = true;
	rule.profiles = ALLOWED_PROFILES;
	rule.protocol = PROTOCOL_ANY;
	rule.program = normalizeProgram(program);
	return rule;
}

vector<WindowsFirewall::Rule> WindowsFirewall::afterAllow(const vector<Rule>& rules, const string& program) {
	vector<Rule> ret;
	for(auto rule: rules) {
		switch(allowAction(rule, program)) {
		case ACTION_REMOVE: continue;
		case ACTION_NARROW: rule.profiles = narrowedProfiles(rule.profiles); break;
		case ACTION_DISABLE: rule.enabled = false; break;
		case ACTION_KEEP: break;
		}
		ret.push_back(std::move(rule));
	}
	ret.push_back(ownRule(program));
	return ret;
}

string WindowsFirewall::profileName(int profile) {
	switch(profile) {
	case PROFILE_DOMAIN: return _("domain network");
	case PROFILE_PRIVATE: return _("private network");
	default: return _("public network");
	}
}

string WindowsFirewall::describeEndpoints(const vector<Endpoint>& endpoints) {
	string ret;
	for(const auto& endpoint: endpoints) {
		if(!ret.empty()) {
			ret += ", ";
		}
		ret += str(F_("%1% port %2%") % (endpoint.protocol == PROTOCOL_UDP ? "UDP" : "TCP") % endpoint.port);
	}
	return ret;
}

string WindowsFirewall::describe(const Verdict& verdict) {
	const auto network = verdict.network.name.empty() ? profileName(verdict.network.profile) :
		str(F_("%1%, %2%") % verdict.network.name % profileName(verdict.network.profile));
	const auto closed = describeEndpoints(verdict.closed);

	string ret;
	switch(verdict.status) {
	case STATUS_UNKNOWN:
		ret = str(F_("Windows Firewall could not be checked: %1%") % verdict.error);
		break;
	case STATUS_ALLOWED:
		ret = str(F_("Windows Firewall lets other users connect to DC++ on this network (%1%).") % network);
		break;
	case STATUS_OFF:
		ret = str(F_("Windows Firewall is turned off on this network (%1%).") % network);
		break;
	case STATUS_OTHER_FIREWALL:
		ret = str(F_("Windows Firewall is turned off on this network (%1%) and %2% is the firewall instead; "
			"make sure that it lets other users connect to DC++.") % network % verdict.otherFirewall);
		break;
	case STATUS_BLOCK_ALL:
		ret = str(F_("Windows Firewall blocks all incoming connections on this network (%1%), so other users can't "
			"connect to DC++. Turn off \"Blocks all incoming connections\" in the firewall settings of Windows "
			"Security, or use passive mode.") % network);
		break;
	case STATUS_BLOCKED:
		ret = str(F_("Windows Firewall blocks other users from connecting to DC++ (%1%) on this network (%2%); "
			"blocked by: %3%.") % closed % network % Util::toString(", ", verdict.blockRules));
		break;
	case STATUS_NOT_ALLOWED:
		ret = str(F_("Windows Firewall has no rule that lets other users connect to DC++ (%1%) on this network (%2%).") %
			closed % network);
		break;
	case STATUS_PUBLIC:
		ret = str(F_("This network (%1%) is set to public in Windows, and Windows Firewall doesn't let other users "
			"connect to DC++ (%2%) on public networks. If this is a home or work network, set it to private in "
			"the network settings of Windows.") % network % closed);
		break;
	}

	if(verdict.managed && verdict.problem()) {
		ret += ' ';
		ret += _("Windows Firewall is managed by your organization; ask your administrator to allow DC++.");
	}

	return ret;
}

int WindowsFirewall::helperResult(long hr) {
	if(hr >= 0) {
		return HELPER_OK;
	}
#ifdef _WIN32
	if(hr == E_ACCESSDENIED) {
		return HELPER_ACCESS_DENIED;
	}
#endif
	return HELPER_FAILED;
}

#ifdef _WIN32

namespace {

template<typename T>
class ComPtr {
public:
	ComPtr() = default;
	ComPtr(ComPtr&& other) noexcept : p(other.p) { other.p = nullptr; }
	ComPtr& operator=(ComPtr&& other) noexcept { std::swap(p, other.p); return *this; }
	ComPtr(const ComPtr&) = delete;
	ComPtr& operator=(const ComPtr&) = delete;
	~ComPtr() { reset(); }

	T* operator->() const { return p; }
	T* get() const { return p; }
	explicit operator bool() const { return p != nullptr; }

	T** put() { reset(); return &p; }
	void** putVoid() { return reinterpret_cast<void**>(put()); }

	void reset() {
		if(p) {
			p->Release();
			p = nullptr;
		}
	}

private:
	T* p = nullptr;
};

class Bstr {
public:
	Bstr() = default;
	explicit Bstr(const string& s) : b(::SysAllocString(Text::utf8ToWide(s).c_str())) { }
	Bstr(const Bstr&) = delete;
	Bstr& operator=(const Bstr&) = delete;
	~Bstr() { reset(); }

	BSTR get() const { return b; }
	BSTR* put() { reset(); return &b; }
	string str() const { return b ? Text::wideToUtf8(wstring(b, ::SysStringLen(b))) : string(); }

private:
	void reset() {
		if(b) {
			::SysFreeString(b);
			b = nullptr;
		}
	}

	BSTR b = nullptr;
};

const long PROTOCOL_ANY_VALUE = WindowsFirewall::PROTOCOL_ANY; // NET_FW_IP_PROTOCOL_ANY, missing from MinGW
const long RULE_CATEGORY_FIREWALL = 2; // NET_FW_RULE_CATEGORY_FIREWALL

string errorText(HRESULT hr) {
	char code[16];
	std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(hr));
	return str(F_("%1% (%2%)") % Util::translateError(hr) % code);
}

string expandEnvironment(const string& s) {
	if(s.find('%') == string::npos) {
		return s;
	}
	const auto source = Text::utf8ToWide(s);
	auto size = ::ExpandEnvironmentStringsW(source.c_str(), nullptr, 0);
	if(!size) {
		return s;
	}
	wstring buf(size, L'\0');
	size = ::ExpandEnvironmentStringsW(source.c_str(), &buf[0], size);
	if(!size || size > buf.size()) {
		return s;
	}
	buf.resize(size - 1);
	return Text::wideToUtf8(buf);
}

WindowsFirewall::Rule readRule(INetFwRule* com) {
	// Every output starts zeroed: the in-process INetFwRule ORs Profiles and SecureFlags into
	// the value it is given instead of setting it.
	WindowsFirewall::Rule rule;
	Bstr text;

	if(SUCCEEDED(com->get_Name(text.put()))) rule.name = text.str();
	if(SUCCEEDED(com->get_Grouping(text.put()))) rule.group = text.str();

	VARIANT_BOOL enabled = VARIANT_FALSE;
	if(SUCCEEDED(com->get_Enabled(&enabled))) rule.enabled = enabled != VARIANT_FALSE;

	NET_FW_ACTION action = NET_FW_ACTION_BLOCK;
	if(SUCCEEDED(com->get_Action(&action))) rule.allow = action == NET_FW_ACTION_ALLOW;

	long profiles = 0;
	if(SUCCEEDED(com->get_Profiles(&profiles))) rule.profiles = profiles;

	long protocol = 0;
	if(SUCCEEDED(com->get_Protocol(&protocol))) rule.protocol = static_cast<int>(protocol);

	if(SUCCEEDED(com->get_ApplicationName(text.put()))) {
		rule.program = WindowsFirewall::normalizeProgram(expandEnvironment(text.str()));
	}
	if(SUCCEEDED(com->get_ServiceName(text.put()))) rule.service = text.str();
	if(SUCCEEDED(com->get_LocalPorts(text.put()))) rule.localPorts = text.str();
	if(SUCCEEDED(com->get_RemoteAddresses(text.put()))) rule.remoteAddresses = text.str();

	if(rule.localPorts.empty()) rule.localPorts = "*";
	if(rule.remoteAddresses.empty()) rule.remoteAddresses = "*";

	ComPtr<INetFwRule3> rule3;
	if(SUCCEEDED(com->QueryInterface(__uuidof(INetFwRule3), rule3.putVoid()))) {
		if(SUCCEEDED(rule3->get_LocalAppPackageId(text.put()))) rule.package = text.str();

		long secureFlags = 0;
		if(SUCCEEDED(rule3->get_SecureFlags(&secureFlags))) rule.secure = secureFlags != 0;
	}

	return rule;
}

struct ComRule {
	ComPtr<INetFwRule> com;
	WindowsFirewall::Rule rule;
};

HRESULT readInboundRules(INetFwRules* rules, vector<ComRule>& out) {
	ComPtr<IUnknown> unknown;
	auto hr = rules->get__NewEnum(unknown.put());
	if(FAILED(hr)) {
		return hr;
	}

	ComPtr<IEnumVARIANT> items;
	hr = unknown->QueryInterface(__uuidof(IEnumVARIANT), items.putVoid());
	if(FAILED(hr)) {
		return hr;
	}

	for(;;) {
		VARIANT item;
		::VariantInit(&item);
		ULONG fetched = 0;
		if(items->Next(1, &item, &fetched) != S_OK || fetched == 0) {
			break;
		}

		ComRule entry;
		if((item.vt == VT_DISPATCH || item.vt == VT_UNKNOWN) && item.punkVal) {
			item.punkVal->QueryInterface(__uuidof(INetFwRule), entry.com.putVoid());
		}
		::VariantClear(&item);

		auto direction = NET_FW_RULE_DIR_OUT;
		if(!entry.com || FAILED(entry.com->get_Direction(&direction)) || direction != NET_FW_RULE_DIR_IN) {
			continue;
		}

		entry.rule = readRule(entry.com.get());
		out.push_back(std::move(entry));
	}

	return S_OK;
}

bool hasFirewallCategory(INetFwProduct* product) {
	VARIANT categories;
	::VariantInit(&categories);
	if(FAILED(product->get_RuleCategories(&categories))) {
		return true;
	}

	bool ret = true;
	if((categories.vt & VT_ARRAY) && categories.parray) {
		ret = false;
		LONG lower = 0, upper = -1;
		::SafeArrayGetLBound(categories.parray, 1, &lower);
		::SafeArrayGetUBound(categories.parray, 1, &upper);
		for(LONG i = lower; i <= upper && !ret; ++i) {
			VARIANT category;
			::VariantInit(&category);
			if((categories.vt & VT_TYPEMASK) == VT_VARIANT && SUCCEEDED(::SafeArrayGetElement(categories.parray, &i, &category))) {
				VARIANT number;
				::VariantInit(&number);
				if(SUCCEEDED(::VariantChangeType(&number, &category, 0, VT_I4))) {
					ret = number.lVal == RULE_CATEGORY_FIREWALL;
				}
				::VariantClear(&number);
			} else if((categories.vt & VT_TYPEMASK) == VT_I4) {
				LONG number = 0;
				if(SUCCEEDED(::SafeArrayGetElement(categories.parray, &i, &number))) {
					ret = number == RULE_CATEGORY_FIREWALL;
				}
			}
			::VariantClear(&category);
		}
	}
	::VariantClear(&categories);
	return ret;
}

string otherFirewalls() {
	ComPtr<INetFwProducts> products;
	if(FAILED(::CoCreateInstance(__uuidof(NetFwProducts), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwProducts), products.putVoid()))) {
		return string();
	}

	long count = 0;
	if(FAILED(products->get_Count(&count))) {
		return string();
	}

	vector<string> names;
	for(long i = 0; i < count; ++i) {
		ComPtr<INetFwProduct> product;
		Bstr name;
		if(SUCCEEDED(products->Item(i, product.put())) && hasFirewallCategory(product.get()) &&
			SUCCEEDED(product->get_DisplayName(name.put())))
		{
			auto s = name.str();
			if(!s.empty() && std::find(names.begin(), names.end(), s) == names.end()) {
				names.push_back(s);
			}
		}
	}
	return Util::toString(", ", names);
}

HRESULT openPolicy(ComPtr<INetFwPolicy2>& policy) {
	return ::CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwPolicy2), policy.putVoid());
}

/* Rules can share a name, and INetFwRules::Remove goes by name; rename the rule first so
that only it goes. */
HRESULT removeRule(INetFwRules* rules, INetFwRule* rule) {
	GUID guid = { };
	auto hr = ::CoCreateGuid(&guid);
	if(FAILED(hr)) {
		return hr;
	}
	wchar_t buf[64];
	if(!::StringFromGUID2(guid, buf, 64)) {
		return E_FAIL;
	}

	Bstr name(WindowsFirewall::RULE_NAME + " " + Text::wideToUtf8(buf));
	hr = rule->put_Name(name.get());
	if(FAILED(hr)) {
		return hr;
	}
	return rules->Remove(name.get());
}

void readNetwork(const GUID& adapter, WindowsFirewall::Network& network) {
	ComPtr<INetworkListManager> manager;
	if(FAILED(::CoCreateInstance(__uuidof(NetworkListManager), nullptr, CLSCTX_ALL, __uuidof(INetworkListManager), manager.putVoid()))) {
		return;
	}

	ComPtr<IEnumNetworkConnections> connections;
	if(FAILED(manager->GetNetworkConnections(connections.put()))) {
		return;
	}

	for(;;) {
		ComPtr<INetworkConnection> connection;
		ULONG fetched = 0;
		if(connections->Next(1, connection.put(), &fetched) != S_OK || fetched == 0) {
			break;
		}

		GUID id = { };
		if(FAILED(connection->GetAdapterId(&id)) || !::IsEqualGUID(id, adapter)) {
			continue;
		}

		ComPtr<INetwork> net;
		if(FAILED(connection->GetNetwork(net.put()))) {
			break;
		}

		auto category = NLM_NETWORK_CATEGORY_PUBLIC;
		if(SUCCEEDED(net->GetCategory(&category))) {
			network.profile = category == NLM_NETWORK_CATEGORY_DOMAIN_AUTHENTICATED ? WindowsFirewall::PROFILE_DOMAIN :
				category == NLM_NETWORK_CATEGORY_PRIVATE ? WindowsFirewall::PROFILE_PRIVATE : WindowsFirewall::PROFILE_PUBLIC;
		}

		Bstr name;
		if(SUCCEEDED(net->GetName(name.put()))) {
			network.name = name.str();
		}
		break;
	}
}

string addressText(const SOCKET_ADDRESS& address) {
	char buf[NI_MAXHOST] = { 0 };
	if(::getnameinfo(address.lpSockaddr, address.iSockaddrLength, buf, sizeof(buf), nullptr, 0, NI_NUMERICHOST) != 0) {
		return string();
	}
	string ret = buf;
	const auto zone = ret.find('%');
	return zone == string::npos ? ret : ret.substr(0, zone);
}

} // namespace

WindowsFirewall::ComScope::ComScope() :
initialized(SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)))
{
}

WindowsFirewall::ComScope::~ComScope() {
	if(initialized) {
		::CoUninitialize();
	}
}

WindowsFirewall::Policy WindowsFirewall::read() {
	Policy policy;

	ComPtr<INetFwPolicy2> firewall;
	auto hr = openPolicy(firewall);
	long currentProfiles = 0;
	if(SUCCEEDED(hr)) {
		hr = firewall->get_CurrentProfileTypes(&currentProfiles);
	}
	policy.currentProfiles = currentProfiles;
	if(FAILED(hr)) {
		policy.error = errorText(hr);
		return policy;
	}

	for(auto profile: { PROFILE_DOMAIN, PROFILE_PRIVATE, PROFILE_PUBLIC }) {
		auto& state = policy.state(profile);
		const auto type = static_cast<NET_FW_PROFILE_TYPE2>(profile);
		VARIANT_BOOL enabled = VARIANT_FALSE, blockAll = VARIANT_FALSE;
		NET_FW_ACTION action = NET_FW_ACTION_BLOCK;
		if(SUCCEEDED(firewall->get_FirewallEnabled(type, &enabled))) state.enabled = enabled != VARIANT_FALSE;
		if(SUCCEEDED(firewall->get_BlockAllInboundTraffic(type, &blockAll))) state.blockAllInbound = blockAll != VARIANT_FALSE;
		if(SUCCEEDED(firewall->get_DefaultInboundAction(type, &action))) state.defaultInboundAllow = action == NET_FW_ACTION_ALLOW;
	}

	NET_FW_MODIFY_STATE modifyState = NET_FW_MODIFY_STATE_OK;
	if(SUCCEEDED(firewall->get_LocalPolicyModifyState(&modifyState))) {
		policy.modifyState = modifyState;
	}

	ComPtr<INetFwRules> rules;
	vector<ComRule> inbound;
	hr = firewall->get_Rules(rules.put());
	if(SUCCEEDED(hr)) {
		hr = readInboundRules(rules.get(), inbound);
	}
	if(FAILED(hr)) {
		policy.error = errorText(hr);
		return policy;
	}
	for(auto& entry: inbound) {
		policy.rules.push_back(std::move(entry.rule));
	}

	policy.otherFirewall = otherFirewalls();
	policy.read = true;
	return policy;
}

WindowsFirewall::Network WindowsFirewall::incomingNetwork(bool v6, const string& bindAddress) {
	Network network;

	ULONG size = 16 * 1024;
	vector<uint8_t> buffer;
	ULONG ret = ERROR_BUFFER_OVERFLOW;
	for(int i = 0; i < 3 && ret == ERROR_BUFFER_OVERFLOW; ++i) {
		buffer.resize(size);
		ret = ::GetAdaptersAddresses(v6 ? AF_INET6 : AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
			nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &size);
	}
	if(ret != NO_ERROR) {
		return network;
	}
	const auto adapters = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.data());

	const IP_ADAPTER_ADDRESSES* found = nullptr;
	if(!bindAddress.empty() && bindAddress != "0.0.0.0" && bindAddress != "::") {
		for(auto adapter = adapters; adapter && !found; adapter = adapter->Next) {
			for(auto address = adapter->FirstUnicastAddress; address; address = address->Next) {
				if(addressText(address->Address) == bindAddress) {
					found = adapter;
					break;
				}
			}
		}
	} else {
		// Any routable address picks the default route; this one is reserved for documentation
		// and is never sent anything.
		sockaddr_storage destination = { };
		if(v6) {
			auto& a = reinterpret_cast<sockaddr_in6&>(destination);
			a.sin6_family = AF_INET6;
			::inet_pton(AF_INET6, "2001:db8::1", &a.sin6_addr);
		} else {
			auto& a = reinterpret_cast<sockaddr_in&>(destination);
			a.sin_family = AF_INET;
			::inet_pton(AF_INET, "192.0.2.1", &a.sin_addr);
		}

		DWORD index = 0;
		if(::GetBestInterfaceEx(reinterpret_cast<sockaddr*>(&destination), &index) == NO_ERROR) {
			for(auto adapter = adapters; adapter; adapter = adapter->Next) {
				if((v6 ? adapter->Ipv6IfIndex : adapter->IfIndex) == index) {
					found = adapter;
					break;
				}
			}
		}
	}

	GUID guid = { };
	if(found && found->AdapterName && SUCCEEDED(::IIDFromString(Text::utf8ToWide(found->AdapterName).c_str(), &guid))) {
		readNetwork(guid, network);
	}

	return network;
}

long WindowsFirewall::allowProgram(const string& program) {
	ComPtr<INetFwPolicy2> firewall;
	auto hr = openPolicy(firewall);
	if(FAILED(hr)) {
		return hr;
	}

	ComPtr<INetFwRules> rules;
	hr = firewall->get_Rules(rules.put());
	if(FAILED(hr)) {
		return hr;
	}

	vector<ComRule> inbound;
	hr = readInboundRules(rules.get(), inbound);
	if(FAILED(hr)) {
		return hr;
	}

	const auto normalized = normalizeProgram(program);
	vector<INetFwRule*> earlier;
	for(auto& entry: inbound) {
		switch(allowAction(entry.rule, normalized)) {
		case ACTION_KEEP: break;
		case ACTION_REMOVE: earlier.push_back(entry.com.get()); break;
		case ACTION_NARROW: hr = entry.com->put_Profiles(narrowedProfiles(entry.rule.profiles)); break;
		case ACTION_DISABLE: hr = entry.com->put_Enabled(VARIANT_FALSE); break;
		}
		if(FAILED(hr)) {
			return hr;
		}
	}

	ComPtr<INetFwRule> rule;
	hr = ::CoCreateInstance(__uuidof(NetFwRule), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwRule), rule.putVoid());
	if(FAILED(hr)) {
		return hr;
	}

	Bstr name(RULE_NAME), group(RULE_GROUP), path(program),
		description("Lets other users connect to DC++ on private and domain networks. "
			"Added by DC++; removed when DC++ is uninstalled.");
	if(FAILED(hr = rule->put_Name(name.get())) ||
		FAILED(hr = rule->put_Grouping(group.get())) ||
		FAILED(hr = rule->put_Description(description.get())) ||
		FAILED(hr = rule->put_ApplicationName(path.get())) ||
		FAILED(hr = rule->put_Protocol(PROTOCOL_ANY_VALUE)) ||
		FAILED(hr = rule->put_Direction(NET_FW_RULE_DIR_IN)) ||
		FAILED(hr = rule->put_Action(NET_FW_ACTION_ALLOW)) ||
		FAILED(hr = rule->put_Profiles(ALLOWED_PROFILES)) ||
		FAILED(hr = rule->put_Enabled(VARIANT_TRUE)) ||
		FAILED(hr = rules->Add(rule.get())))
	{
		return hr;
	}

	// The new rule is in place; the ones that earlier runs added go.
	for(auto old: earlier) {
		hr = removeRule(rules.get(), old);
		if(FAILED(hr)) {
			return hr;
		}
	}

	return S_OK;
}

long WindowsFirewall::removeProgram(const string& program) {
	ComPtr<INetFwPolicy2> firewall;
	auto hr = openPolicy(firewall);
	if(FAILED(hr)) {
		return hr;
	}

	ComPtr<INetFwRules> rules;
	hr = firewall->get_Rules(rules.put());
	if(FAILED(hr)) {
		return hr;
	}

	vector<ComRule> inbound;
	hr = readInboundRules(rules.get(), inbound);
	if(FAILED(hr)) {
		return hr;
	}

	const auto normalized = normalizeProgram(program);
	for(auto& entry: inbound) {
		if(allowAction(entry.rule, normalized) == ACTION_REMOVE) {
			hr = removeRule(rules.get(), entry.com.get());
			if(FAILED(hr)) {
				return hr;
			}
		}
	}

	return S_OK;
}

string WindowsFirewall::currentProgram() {
	wstring buf(MAX_PATH, L'\0');
	for(;;) {
		const auto length = ::GetModuleFileNameW(nullptr, &buf[0], static_cast<DWORD>(buf.size()));
		if(length == 0) {
			return string();
		}
		if(length < buf.size()) {
			buf.resize(length);
			return Text::wideToUtf8(buf);
		}
		buf.resize(buf.size() * 2);
	}
}

int WindowsFirewall::runElevated(void* window, const string& argument) {
	const auto program = Text::utf8ToWide(currentProgram());
	const auto parameters = Text::utf8ToWide(argument);
	if(program.empty()) {
		return HELPER_NOT_STARTED;
	}

	SHELLEXECUTEINFOW info = { };
	info.cbSize = sizeof(info);
	info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
	info.hwnd = static_cast<HWND>(window);
	info.lpVerb = L"runas";
	info.lpFile = program.c_str();
	info.lpParameters = parameters.c_str();
	info.nShow = SW_HIDE;

	if(!::ShellExecuteExW(&info)) {
		return ::GetLastError() == ERROR_CANCELLED ? HELPER_CANCELED : HELPER_NOT_STARTED;
	}
	if(!info.hProcess) {
		return HELPER_NOT_STARTED;
	}

	DWORD code = HELPER_FAILED;
	if(::WaitForSingleObject(info.hProcess, 2 * 60 * 1000) != WAIT_OBJECT_0 || !::GetExitCodeProcess(info.hProcess, &code)) {
		code = HELPER_FAILED;
	}
	::CloseHandle(info.hProcess);
	return static_cast<int>(code);
}

#else // _WIN32

WindowsFirewall::ComScope::ComScope() : initialized(false) { }
WindowsFirewall::ComScope::~ComScope() { }

WindowsFirewall::Policy WindowsFirewall::read() {
	Policy policy;
	policy.error = _("Windows Firewall is only on Windows");
	return policy;
}

WindowsFirewall::Network WindowsFirewall::incomingNetwork(bool, const string&) { return Network(); }
long WindowsFirewall::allowProgram(const string&) { return -1; }
long WindowsFirewall::removeProgram(const string&) { return -1; }
string WindowsFirewall::currentProgram() { return string(); }
int WindowsFirewall::runElevated(void*, const string&) { return HELPER_NOT_STARTED; }

#endif // _WIN32

} // namespace dcpp
