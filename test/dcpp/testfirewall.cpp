// Copyright (C) 2026 iceman50
#include "testbase.h"

#include <iostream>
#include <string>
#include <vector>

#include <dcpp/connectivity/WindowsFirewall.h>

using namespace dcpp;

namespace {

using WF = WindowsFirewall;

const string program = WF::normalizeProgram("C:\\Program Files\\DC++\\DCPlusPlus.exe");
const WF::Endpoint tcp { WF::PROTOCOL_TCP, 1412 };
const WF::Endpoint tls { WF::PROTOCOL_TCP, 1413 };
const WF::Endpoint udp { WF::PROTOCOL_UDP, 1414 };
const vector<WF::Endpoint> endpoints { tcp, tls, udp };

WF::Network network(int profile) {
	WF::Network ret;
	ret.profile = profile;
	return ret;
}

WF::Policy policy(vector<WF::Rule> rules = vector<WF::Rule>()) {
	WF::Policy ret;
	ret.read = true;
	ret.currentProfiles = WF::PROFILE_PRIVATE;
	ret.rules = std::move(rules);
	return ret;
}

WF::Rule rule(const string& name, bool allow, long profiles, int protocol = WF::PROTOCOL_ANY, const string& ports = "*") {
	WF::Rule ret;
	ret.name = name;
	ret.allow = allow;
	ret.profiles = profiles;
	ret.protocol = protocol;
	ret.localPorts = ports;
	ret.program = program;
	return ret;
}

// The rules Windows makes when its security alert about a program is canceled.
vector<WF::Rule> alertBlockRules(long profiles) {
	return { rule("dcplusplus.exe", false, profiles, WF::PROTOCOL_TCP), rule("dcplusplus.exe", false, profiles, WF::PROTOCOL_UDP) };
}

WF::Verdict evaluate(const WF::Policy& p, int profile = WF::PROFILE_PRIVATE) {
	return WF::evaluate(p, network(profile), program, endpoints);
}

} // namespace

TEST(testfirewall, program_paths_compare_without_case_or_slash_direction) {
	EXPECT_EQ("c:\\program files\\dc++\\dcplusplus.exe", WF::normalizeProgram("C:/Program Files/DC++/DCPlusPlus.EXE"));
}

TEST(testfirewall, local_ports_match_single_ports_lists_and_ranges) {
	EXPECT_TRUE(WF::portMatches("*", 1412));
	EXPECT_TRUE(WF::portMatches("1412", 1412));
	EXPECT_TRUE(WF::portMatches("80,1412", 1412));
	EXPECT_TRUE(WF::portMatches("80, 1400-1500", 1412));
	EXPECT_TRUE(WF::portMatches("1400 - 1412", 1412));
	EXPECT_FALSE(WF::portMatches("1413", 1412));
	EXPECT_FALSE(WF::portMatches("1500-1400", 1412));
	EXPECT_FALSE(WF::portMatches("", 1412));
	EXPECT_FALSE(WF::portMatches("RPC-EPMap", 1412));
	EXPECT_FALSE(WF::portMatches("IPHTTPS,70000", 1412));
}

TEST(testfirewall, a_rule_that_allows_the_program_opens_every_port) {
	auto p = policy({ rule("DC++", true, WF::PROFILE_PRIVATE) });

	auto verdict = evaluate(p);
	EXPECT_EQ(WF::STATUS_ALLOWED, verdict.status);
	EXPECT_TRUE(verdict.closed.empty());
	EXPECT_FALSE(verdict.problem());

	// the rule is for private networks only.
	verdict = evaluate(p, WF::PROFILE_DOMAIN);
	EXPECT_EQ(WF::STATUS_NOT_ALLOWED, verdict.status);
	EXPECT_EQ(endpoints, verdict.closed);
}

TEST(testfirewall, without_a_rule_the_program_is_not_allowed_and_can_be_fixed) {
	auto verdict = evaluate(policy());
	EXPECT_EQ(WF::STATUS_NOT_ALLOWED, verdict.status);
	EXPECT_EQ(endpoints, verdict.closed);
	EXPECT_TRUE(verdict.blockRules.empty());
	EXPECT_TRUE(verdict.canFix);
	EXPECT_TRUE(verdict.problem());
}

TEST(testfirewall, block_rules_win_over_allow_rules) {
	auto rules = alertBlockRules(WF::PROFILE_PRIVATE | WF::PROFILE_PUBLIC);
	rules.push_back(rule("DC++", true, WF::PROFILE_ALL));

	auto verdict = evaluate(policy(rules));
	EXPECT_EQ(WF::STATUS_BLOCKED, verdict.status);
	EXPECT_EQ(endpoints, verdict.closed);
	EXPECT_EQ(vector<string>{ "dcplusplus.exe" }, verdict.blockRules);
	EXPECT_TRUE(verdict.canFix);
}

TEST(testfirewall, port_rules_for_every_program_cover_the_ports_they_name) {
	auto allowTcp = rule("Ports", true, WF::PROFILE_ALL, WF::PROTOCOL_TCP, "1400-1413");
	allowTcp.program.clear();

	auto verdict = evaluate(policy({ allowTcp }));
	EXPECT_EQ(WF::STATUS_NOT_ALLOWED, verdict.status);
	EXPECT_EQ(vector<WF::Endpoint>{ udp }, verdict.closed);

	auto blockUdp = rule("No search", false, WF::PROFILE_ALL, WF::PROTOCOL_UDP, "1414");
	blockUdp.program.clear();
	verdict = evaluate(policy({ rule("DC++", true, WF::PROFILE_ALL), blockUdp }));
	EXPECT_EQ(WF::STATUS_BLOCKED, verdict.status);
	EXPECT_EQ(vector<WF::Endpoint>{ udp }, verdict.closed);
	// a rule for every program is not DC++'s to change.
	EXPECT_FALSE(verdict.canFix);
}

TEST(testfirewall, rules_that_do_not_apply_to_the_program_are_ignored) {
	auto other = rule("Other", true, WF::PROFILE_ALL);
	other.program = WF::normalizeProgram("C:\\Other\\DCPlusPlus.exe");
	auto disabled = rule("Disabled", true, WF::PROFILE_ALL);
	disabled.enabled = false;
	auto service = rule("Service", true, WF::PROFILE_ALL);
	service.service = "*";
	auto package = rule("Package", true, WF::PROFILE_ALL);
	package.package = "S-1-15-2-1";
	auto secure = rule("Secure", true, WF::PROFILE_ALL);
	secure.secure = true;
	auto subnet = rule("Subnet", true, WF::PROFILE_ALL);
	subnet.remoteAddresses = "LocalSubnet";
	auto publicOnly = rule("Public", true, WF::PROFILE_PUBLIC);

	auto verdict = evaluate(policy({ other, disabled, service, package, secure, subnet, publicOnly }));
	EXPECT_EQ(WF::STATUS_NOT_ALLOWED, verdict.status);
	EXPECT_EQ(endpoints, verdict.closed);

	// and so are block rules for some remote addresses only.
	auto blockSome = rule("Block some", false, WF::PROFILE_ALL);
	blockSome.remoteAddresses = "10.0.0.1";
	EXPECT_EQ(WF::STATUS_ALLOWED, evaluate(policy({ rule("DC++", true, WF::PROFILE_ALL), blockSome })).status);
}

TEST(testfirewall, block_all_incoming_closes_every_port_and_is_not_fixed) {
	auto p = policy({ rule("DC++", true, WF::PROFILE_ALL) });
	p.privateNetwork.blockAllInbound = true;

	auto verdict = evaluate(p);
	EXPECT_EQ(WF::STATUS_BLOCK_ALL, verdict.status);
	EXPECT_EQ(endpoints, verdict.closed);
	EXPECT_FALSE(verdict.canFix);

	p.privateNetwork.blockAllInbound = false;
	p.modifyState = WF::MODIFY_INBOUND_BLOCKED;
	EXPECT_EQ(WF::STATUS_BLOCK_ALL, evaluate(p).status);
}

TEST(testfirewall, a_firewall_that_is_off_names_the_other_firewall) {
	auto p = policy();
	p.privateNetwork.enabled = false;
	EXPECT_EQ(WF::STATUS_OFF, evaluate(p).status);

	p.otherFirewall = "Example Firewall";
	auto verdict = evaluate(p);
	EXPECT_EQ(WF::STATUS_OTHER_FIREWALL, verdict.status);
	EXPECT_FALSE(verdict.problem());
	EXPECT_NE(string::npos, WF::describe(verdict).find("Example Firewall"));

	// another product doesn't matter while Windows Firewall is on for this network.
	EXPECT_EQ(WF::STATUS_NOT_ALLOWED, evaluate(p, WF::PROFILE_DOMAIN).status);
}

TEST(testfirewall, an_inbound_default_of_allow_opens_every_port) {
	auto p = policy();
	p.privateNetwork.defaultInboundAllow = true;
	EXPECT_EQ(WF::STATUS_ALLOWED, evaluate(p).status);

	p.rules = alertBlockRules(WF::PROFILE_PRIVATE);
	EXPECT_EQ(WF::STATUS_BLOCKED, evaluate(p).status);
}

TEST(testfirewall, public_networks_are_never_fixed) {
	auto verdict = evaluate(policy(), WF::PROFILE_PUBLIC);
	EXPECT_EQ(WF::STATUS_PUBLIC, verdict.status);
	EXPECT_FALSE(verdict.canFix);
	EXPECT_NE(string::npos, WF::describe(verdict).find("set it to private"));

	verdict = evaluate(policy(alertBlockRules(WF::PROFILE_PUBLIC)), WF::PROFILE_PUBLIC);
	EXPECT_EQ(WF::STATUS_PUBLIC, verdict.status);
	EXPECT_FALSE(verdict.canFix);

	// a rule allowing DC++ on public networks, made by the user, counts.
	EXPECT_EQ(WF::STATUS_ALLOWED, evaluate(policy({ rule("DC++", true, WF::PROFILE_PUBLIC) }), WF::PROFILE_PUBLIC).status);
}

TEST(testfirewall, group_policy_makes_problems_unfixable) {
	auto p = policy();
	p.modifyState = WF::MODIFY_GROUP_POLICY;

	auto verdict = evaluate(p);
	EXPECT_EQ(WF::STATUS_NOT_ALLOWED, verdict.status);
	EXPECT_TRUE(verdict.managed);
	EXPECT_FALSE(verdict.canFix);
	EXPECT_NE(string::npos, WF::describe(verdict).find("administrator"));
}

TEST(testfirewall, allowing_keeps_alert_block_rules_for_public_networks_only) {
	auto all = rule("all", false, WF::PROFILE_ALL, WF::PROTOCOL_TCP);
	auto privatePublic = rule("private and public", false, WF::PROFILE_PRIVATE | WF::PROFILE_PUBLIC);
	auto privateOnly = rule("private", false, WF::PROFILE_PRIVATE | WF::PROFILE_DOMAIN, WF::PROTOCOL_UDP);
	auto publicOnly = rule("public", false, WF::PROFILE_PUBLIC);

	EXPECT_EQ(WF::ACTION_NARROW, WF::allowAction(all, program));
	EXPECT_EQ(WF::PROFILE_PUBLIC, WF::narrowedProfiles(all.profiles));
	EXPECT_EQ(WF::ACTION_NARROW, WF::allowAction(privatePublic, program));
	EXPECT_EQ(WF::ACTION_DISABLE, WF::allowAction(privateOnly, program));
	EXPECT_EQ(WF::ACTION_KEEP, WF::allowAction(publicOnly, program));

	auto rules = WF::afterAllow({ all, privatePublic, privateOnly, publicOnly }, program);
	ASSERT_EQ(5u, rules.size());
	EXPECT_EQ(WF::PROFILE_PUBLIC, rules[0].profiles);
	EXPECT_EQ(WF::PROFILE_PUBLIC, rules[1].profiles);
	EXPECT_FALSE(rules[2].enabled);
	EXPECT_EQ(WF::PROFILE_PUBLIC, rules[3].profiles);
	EXPECT_TRUE(rules[3].enabled);

	const auto& own = rules[4];
	EXPECT_EQ(WF::RULE_NAME, own.name);
	EXPECT_EQ(WF::RULE_GROUP, own.group);
	EXPECT_TRUE(own.allow);
	EXPECT_EQ(WF::ALLOWED_PROFILES, own.profiles);
	EXPECT_EQ(WF::PROTOCOL_ANY, own.protocol);
	EXPECT_EQ(program, own.program);
}

TEST(testfirewall, allowing_leaves_rules_written_on_purpose) {
	auto ports = rule("ports", false, WF::PROFILE_ALL, WF::PROTOCOL_TCP, "1412");
	auto remote = rule("remote", false, WF::PROFILE_ALL);
	remote.remoteAddresses = "10.0.0.0/8";
	auto otherProgram = rule("other", false, WF::PROFILE_ALL);
	otherProgram.program = WF::normalizeProgram("C:\\Other\\Program.exe");
	auto everyProgram = rule("every", false, WF::PROFILE_ALL);
	everyProgram.program.clear();
	auto allow = rule("allow", true, WF::PROFILE_PRIVATE);
	auto disabled = rule("disabled", false, WF::PROFILE_PRIVATE);
	disabled.enabled = false;

	for(const auto& r: { ports, remote, otherProgram, everyProgram, allow, disabled }) {
		EXPECT_EQ(WF::ACTION_KEEP, WF::allowAction(r, program)) << r.name;
	}

	// a block rule for one of DC++'s ports stays, so the button can't help.
	auto verdict = evaluate(policy({ ports, rule("DC++", true, WF::PROFILE_ALL) }));
	EXPECT_EQ(WF::STATUS_BLOCKED, verdict.status);
	EXPECT_EQ(vector<WF::Endpoint>{ tcp }, verdict.closed);
	EXPECT_FALSE(verdict.canFix);
}

TEST(testfirewall, allowing_again_replaces_the_earlier_rule) {
	auto earlier = WF::ownRule("C:\\PROGRAM FILES\\DC++\\DCPlusPlus.exe");
	earlier.profiles = WF::PROFILE_PRIVATE;
	EXPECT_EQ(WF::ACTION_REMOVE, WF::allowAction(earlier, program));

	// a rule with our name for another copy of DC++ belongs to that copy.
	auto otherCopy = WF::ownRule("D:\\DC++\\DCPlusPlus.exe");
	EXPECT_EQ(WF::ACTION_KEEP, WF::allowAction(otherCopy, program));

	auto rules = WF::afterAllow({ earlier, otherCopy }, program);
	ASSERT_EQ(2u, rules.size());
	EXPECT_EQ(otherCopy.program, rules[0].program);
	EXPECT_EQ(program, rules[1].program);
	EXPECT_EQ(WF::ALLOWED_PROFILES, rules[1].profiles);
}

TEST(testfirewall, an_unknown_network_is_taken_to_be_the_most_trusted_current_one) {
	EXPECT_EQ(WF::PROFILE_DOMAIN, WF::likelyProfile(WF::PROFILE_DOMAIN | WF::PROFILE_PUBLIC));
	EXPECT_EQ(WF::PROFILE_PRIVATE, WF::likelyProfile(WF::PROFILE_PRIVATE | WF::PROFILE_PUBLIC));
	EXPECT_EQ(WF::PROFILE_PUBLIC, WF::likelyProfile(WF::PROFILE_PUBLIC));
	EXPECT_EQ(WF::PROFILE_PUBLIC, WF::likelyProfile(0));

	auto p = policy();
	p.currentProfiles = WF::PROFILE_PRIVATE | WF::PROFILE_PUBLIC;
	auto verdict = evaluate(p, 0);
	EXPECT_EQ(WF::PROFILE_PRIVATE, verdict.network.profile);
	EXPECT_EQ(WF::STATUS_NOT_ALLOWED, verdict.status);
}

TEST(testfirewall, descriptions_name_the_ports_the_network_and_the_rules) {
	auto rules = alertBlockRules(WF::PROFILE_PRIVATE);
	auto p = policy(rules);
	WF::Network home;
	home.profile = WF::PROFILE_PRIVATE;
	home.name = "Home";

	const auto text = WF::describe(WF::evaluate(p, home, program, endpoints));
	EXPECT_NE(string::npos, text.find("TCP port 1412, TCP port 1413, UDP port 1414")) << text;
	EXPECT_NE(string::npos, text.find("Home, private network")) << text;
	EXPECT_NE(string::npos, text.find("dcplusplus.exe")) << text;

	WF::Policy unread;
	unread.error = "Access is denied";
	const auto verdict = WF::evaluate(unread, home, program, endpoints);
	EXPECT_EQ(WF::STATUS_UNKNOWN, verdict.status);
	EXPECT_FALSE(verdict.problem());
	EXPECT_NE(string::npos, WF::describe(verdict).find("Access is denied"));
}

TEST(testfirewall, verdicts_compare_by_what_is_reported) {
	auto a = evaluate(policy());
	auto b = evaluate(policy());
	EXPECT_EQ(a, b);
	b = evaluate(policy({ rule("DC++", true, WF::PROFILE_ALL) }));
	EXPECT_NE(a, b);
}

#ifdef _WIN32
// Reads this computer's firewall without changing it; nothing here needs administrator rights.
TEST(testfirewall, the_firewall_of_this_computer_can_be_read) {
	WF::ComScope com;
	const auto p = WF::read();
	if(!p.read) {
		GTEST_SKIP() << "Windows Firewall could not be read: " << p.error;
	}
	EXPECT_NE(0, p.currentProfiles);

	// Windows ORs Profiles into the value it is given; stray bits mean an uninitialized read.
	for(const auto& r: p.rules) {
		EXPECT_TRUE(r.profiles == WF::PROFILE_ALL || (r.profiles & ~7L) == 0) << r.name << ": " << r.profiles;
	}

	const auto self = WF::currentProgram();
	EXPECT_FALSE(self.empty());

	const auto net = WF::incomingNetwork(false, string());
	const auto verdict = WF::evaluate(p, net, WF::normalizeProgram(self), endpoints);
	EXPECT_NE(WF::STATUS_UNKNOWN, verdict.status);
	EXPECT_FALSE(WF::describe(verdict).empty());
	std::cout << "network profile " << net.profile << ", " << p.rules.size() << " inbound rules: "
		<< WF::describe(verdict) << std::endl;
}
#endif
