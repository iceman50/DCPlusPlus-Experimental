// Copyright (C) 2026 iceman50
#include "testbase.h"

#include <functional>
#include <memory>
#include <vector>

#include <dcpp/connectivity/ConnectivityManager.h>
#include <dcpp/connectivity/Mapper.h>
#include <dcpp/connectivity/mappers/Mapper_NATPMP.h>
#include <dcpp/core/thread/Thread.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/events/LogMessage.h>
#include <dcpp/settings/SettingsManager.h>

// The renewal schedule and its log lines, without a router.
#define private public
#include <dcpp/connectivity/MappingManager.h>
#undef private

using namespace dcpp;

namespace {

class FakeMapper : public Mapper {
public:
	explicit FakeMapper(uint32_t minutes) : Mapper(string(), false), minutes(minutes) { }

	bool init() override { return true; }
	void uninit() override { }
	uint32_t renewal() const override { return minutes; }
	string getDeviceName() override { return "Router"; }
	string getExternalIP() override { return string(); }
	const string& getName() const override { static const string name("Fake"); return name; }

	uint32_t minutes;

private:
	bool add(const string&, const Protocol, const string&) override { return true; }
	bool remove(const string&, const Protocol) override { return true; }
};

class MappingManagerTest : public testing::Test {
protected:
	void SetUp() override {
		SettingsManager::newInstance();
		SettingsManager::getInstance()->set(SettingsManager::LOG_SYSTEM, false);
		LogManager::newInstance();
		TimerManager::newInstance();
		ConnectivityManager::newInstance();
		MappingManager::newInstance();
		manager = MappingManager::getInstance();
	}

	void TearDown() override {
		manager->close();
		MappingManager::deleteInstance();
		ConnectivityManager::deleteInstance();
		TimerManager::deleteInstance();
		LogManager::deleteInstance();
		SettingsManager::deleteInstance();
	}

	size_t logged(const string& text) {
		size_t count = 0;
		for(const auto& message: LogManager::getInstance()->getLastLogs()) {
			if(message->getText().find(text) != string::npos) {
				++count;
			}
		}
		return count;
	}

	MappingManager* manager = nullptr;
};

} // namespace

TEST(testportmapping, nat_pmp_mappings_are_renewed_before_half_their_lifetime) {
	// No lifetime granted: no renewal.
	EXPECT_EQ(0U, Mapper_NATPMP::renewalMinutes(0));
	// Under 2 minutes: renewed (it used to be rounded down to no renewal at all), after a minute.
	EXPECT_EQ(1U, Mapper_NATPMP::renewalMinutes(60));
	EXPECT_EQ(1U, Mapper_NATPMP::renewalMinutes(119));
	EXPECT_EQ(1U, Mapper_NATPMP::renewalMinutes(300));
	// A minute before half the lifetime, as the minute timer may start it up to a minute late.
	EXPECT_EQ(4U, Mapper_NATPMP::renewalMinutes(600));
	EXPECT_EQ(9U, Mapper_NATPMP::renewalMinutes(1200));
	EXPECT_EQ(29U, Mapper_NATPMP::renewalMinutes(3600));
}

TEST_F(MappingManagerTest, renewals_follow_the_mapper_and_retry_a_failure_in_a_minute) {
	FakeMapper mapper(4);

	auto before = GET_TICK();
	manager->renewLater(mapper);
	// No minimum of 10 minutes any more: mappings granted for 10 minutes expire in that time.
	EXPECT_GE(manager->renewal, before + 4 * 60 * 1000);
	EXPECT_LE(manager->renewal, GET_TICK() + 4 * 60 * 1000);

	before = GET_TICK();
	manager->renewLater(mapper, true);
	EXPECT_GE(manager->renewal, before + 60 * 1000);
	EXPECT_LE(manager->renewal, GET_TICK() + 60 * 1000);

	// A mapper that doesn't need renewal stops it.
	mapper.minutes = 0;
	manager->renewLater(mapper);
	EXPECT_EQ(0U, manager->renewal);
}

TEST_F(MappingManagerTest, failed_renewals_are_logged_once_and_so_is_the_next_success) {
	FakeMapper mapper(29);
	const string failed = "Failed to renew the port mappings on the \"Router\" device with the Fake interface";
	const string renewed = "Renewed the port mappings on the \"Router\" device with the Fake interface";

	// Renewals that work, as they usually do, aren't logged.
	manager->renewed(mapper, true);
	EXPECT_EQ(0U, logged(renewed));

	manager->renewed(mapper, false);
	manager->renewed(mapper, false);
	EXPECT_EQ(1U, logged(failed));

	manager->renewed(mapper, true);
	manager->renewed(mapper, true);
	EXPECT_EQ(1U, logged(renewed));

	// Closing the mappings forgets the failure.
	manager->renewed(mapper, false);
	EXPECT_EQ(2U, logged(failed));
	manager->close();
	manager->renewed(mapper, true);
	EXPECT_EQ(1U, logged(renewed));
}
