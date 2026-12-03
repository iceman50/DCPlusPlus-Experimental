// Copyright (C) 2026 iceman50
#include "testbase.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

#include <dcpp/hub/ProtectedIps.h>

using namespace dcpp;
using namespace std::chrono_literals;

namespace {

const uint64_t DAY = ProtectedIps::REFRESH_INTERVAL;
const uint64_t RETRY = ProtectedIps::RETRY_INTERVAL;

ProtectedIps::Resolver table(std::map<string, string> addresses, std::atomic<int>* lookups = nullptr) {
	return [addresses, lookups](const string& host) {
		if(lookups) {
			++*lookups;
		}
		auto i = addresses.find(host);
		return i == addresses.end() ? string() : i->second;
	};
}

}

TEST(ProtectedIpsTest, the_first_refresh_does_not_wait_for_a_day_of_uptime) {
	ProtectedIps ips({ "one.example", "two.example" }, table({ { "one.example", "203.0.113.1" }, { "two.example", "203.0.113.2" } }));
	EXPECT_FALSE(ips.contains("203.0.113.1"));
	EXPECT_TRUE(ips.refreshIfDue(0));
	ips.wait();
	EXPECT_TRUE(ips.contains("203.0.113.1"));
	EXPECT_TRUE(ips.contains("203.0.113.2"));
	EXPECT_FALSE(ips.contains("203.0.113.3"));
}

TEST(ProtectedIpsTest, unresolved_and_private_addresses_are_not_protected) {
	ProtectedIps ips({ "gone.example", "lan.example", "home.example", "real.example" },
		table({ { "lan.example", "10.1.2.3" }, { "home.example", "192.168.1.9" }, { "real.example", "198.51.100.7" } }));
	ips.refreshIfDue(5000);
	ips.wait();
	// A lookup that failed gives an empty address; that must never match an address that failed elsewhere.
	EXPECT_FALSE(ips.contains(""));
	EXPECT_FALSE(ips.contains("10.1.2.3"));
	EXPECT_FALSE(ips.contains("192.168.1.9"));
	EXPECT_TRUE(ips.contains("198.51.100.7"));
}

TEST(ProtectedIpsTest, nothing_is_protected_when_nothing_resolved) {
	ProtectedIps ips({ "gone.example" }, table({}));
	ips.refreshIfDue(0);
	ips.wait();
	EXPECT_FALSE(ips.contains(""));
	EXPECT_FALSE(ips.contains("gone.example"));
}

TEST(ProtectedIpsTest, addresses_are_looked_up_again_after_a_day) {
	std::atomic<int> lookups { 0 };
	ProtectedIps ips({ "one.example" }, table({ { "one.example", "203.0.113.1" } }, &lookups));
	EXPECT_TRUE(ips.refreshIfDue(1000));
	ips.wait();
	EXPECT_EQ(1, lookups.load());

	EXPECT_FALSE(ips.refreshIfDue(1000 + 60 * 1000));
	EXPECT_FALSE(ips.refreshIfDue(1000 + DAY - 1));
	ips.wait();
	EXPECT_EQ(1, lookups.load());

	EXPECT_TRUE(ips.refreshIfDue(1000 + DAY));
	ips.wait();
	EXPECT_EQ(2, lookups.load());
}

TEST(ProtectedIpsTest, a_failed_lookup_is_retried_in_minutes_not_a_day) {
	std::atomic<int> lookups { 0 };
	std::atomic<bool> online { false };
	ProtectedIps ips({ "one.example" }, [&](const string&) {
		++lookups;
		return online ? string("203.0.113.1") : string();
	});
	EXPECT_TRUE(ips.refreshIfDue(0));
	ips.wait();
	EXPECT_FALSE(ips.refreshIfDue(RETRY - 1));
	online = true;
	EXPECT_TRUE(ips.refreshIfDue(RETRY));
	ips.wait();
	EXPECT_TRUE(ips.contains("203.0.113.1"));
	EXPECT_EQ(2, lookups.load());
	EXPECT_FALSE(ips.refreshIfDue(RETRY + RETRY)) << "once found, the next lookup is a day away";
}

TEST(ProtectedIpsTest, a_failed_refresh_keeps_the_addresses_already_known) {
	std::atomic<bool> online { true };
	ProtectedIps ips({ "one.example" }, [&](const string&) { return online ? string("203.0.113.1") : string(); });
	ips.refreshIfDue(0);
	ips.wait();
	online = false;
	EXPECT_TRUE(ips.refreshIfDue(DAY));
	ips.wait();
	EXPECT_TRUE(ips.contains("203.0.113.1"));
}

TEST(ProtectedIpsTest, a_slow_lookup_does_not_hold_up_the_caller) {
	std::mutex mutex;
	std::condition_variable cv;
	bool release = false, entered = false;
	ProtectedIps ips({ "slow.example" }, [&](const string&) {
		std::unique_lock<std::mutex> l(mutex);
		entered = true;
		cv.notify_all();
		cv.wait(l, [&] { return release; });
		return string("203.0.113.1");
	});

	const auto before = std::chrono::steady_clock::now();
	EXPECT_TRUE(ips.refreshIfDue(0));
	EXPECT_LT(std::chrono::steady_clock::now() - before, 500ms) << "refreshIfDue must return while the lookup is still running";
	{
		std::unique_lock<std::mutex> l(mutex);
		ASSERT_TRUE(cv.wait_for(l, 5s, [&] { return entered; }));
	}

	// The addresses can be asked for, and further refreshes refused, while the lookup is blocked.
	EXPECT_FALSE(ips.contains("203.0.113.1"));
	EXPECT_FALSE(ips.refreshIfDue(DAY * 2));

	{
		std::lock_guard<std::mutex> l(mutex);
		release = true;
	}
	cv.notify_all();
	ips.wait();
	EXPECT_TRUE(ips.contains("203.0.113.1"));
}

TEST(ProtectedIpsTest, destroying_waits_for_the_lookup) {
	std::atomic<bool> finished { false };
	{
		ProtectedIps ips({ "one.example" }, [&](const string&) {
			std::this_thread::sleep_for(100ms);
			finished = true;
			return string("203.0.113.1");
		});
		ips.refreshIfDue(0);
	}
	EXPECT_TRUE(finished.load());
}

TEST(ProtectedIpsTest, lookups_can_be_read_while_refreshing) {
	std::atomic<int> turn { 0 };
	ProtectedIps ips({ "one.example" }, [&](const string&) { return string("203.0.113.") + std::to_string(++turn % 200); });
	std::atomic<bool> stop { false };
	std::thread reader([&] {
		while(!stop) {
			ips.contains("203.0.113.1");
		}
	});
	for(uint64_t i = 0; i < 50; ++i) {
		ips.refreshIfDue(i * DAY);
		ips.wait();
	}
	stop = true;
	reader.join();
	EXPECT_EQ(50, turn.load());
}
