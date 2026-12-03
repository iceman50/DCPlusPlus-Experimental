// Copyright (C) 2026 iceman50
#include "testbase.h"

#include <chrono>

#define private public
#include <dcpp/transfer/download/DownloadManager.h>
#undef private
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/settings/SettingsManager.h>

using namespace dcpp;

namespace {

class AutodropTest : public testing::Test {
protected:
	void SetUp() override {
		SettingsManager::newInstance();
		TimerManager::newInstance();
		DownloadManager::newInstance();
		manager = DownloadManager::getInstance();
		auto settings = SettingsManager::getInstance();
		settings->set(SettingsManager::AUTODROP_INTERVAL, 10);
		settings->set(SettingsManager::AUTODROP_ELAPSED, 15);
		settings->set(SettingsManager::AUTODROP_INACTIVITY, 10);
		settings->set(SettingsManager::AUTODROP_SPEED, 1024);
	}

	void TearDown() override {
		DownloadManager::deleteInstance();
		TimerManager::getInstance()->shutdown();
		TimerManager::deleteInstance();
		SettingsManager::deleteInstance();
	}

	// How many of the Second events given by @a ticks run the slow source check.
	size_t checks(const std::vector<uint64_t>& ticks) {
		size_t count = 0;
		for(auto tick: ticks) {
			Lock l(manager->cs);
			if(manager->autodropDue(tick)) {
				++count;
			}
		}
		return count;
	}

	void set(SettingsManager::IntSetting setting, int value) { SettingsManager::getInstance()->set(setting, value); }

	DownloadManager* manager = nullptr;
};

}

TEST_F(AutodropTest, the_check_runs_once_per_interval) {
	Lock l(manager->cs);
	EXPECT_FALSE(manager->autodropDue(1000));
	EXPECT_FALSE(manager->autodropDue(9000));
	EXPECT_TRUE(manager->autodropDue(10000));
	EXPECT_FALSE(manager->autodropDue(11000));
	EXPECT_FALSE(manager->autodropDue(19000));
	EXPECT_TRUE(manager->autodropDue(20003));
	EXPECT_FALSE(manager->autodropDue(21003));
}

TEST_F(AutodropTest, second_events_a_little_early_or_late_do_not_skip_or_repeat_a_check) {
	// Ticks that straddle a whole-second boundary: the old test of the tick's whole seconds being a
	// multiple of the interval skipped one of these checks and ran another twice.
	std::vector<uint64_t> ticks;
	for(uint64_t n = 1; n <= 200; ++n) {
		const uint64_t lateness = (n % 3 == 0) ? 14 : (n % 3 == 1 ? 1 : 7);
		ticks.push_back(999 + n * 1000 + lateness - 8);
	}
	EXPECT_EQ(20U, checks(ticks));
}

TEST_F(AutodropTest, an_interval_of_one_second_checks_on_every_second_event) {
	set(SettingsManager::AUTODROP_INTERVAL, 1);
	std::vector<uint64_t> ticks;
	for(uint64_t n = 1; n <= 100; ++n) {
		// Neighboring events may be a few milliseconds closer than a second.
		ticks.push_back(n * 1000 + ((n % 2) ? 12 : 0));
	}
	EXPECT_EQ(100U, checks(ticks));
}

TEST_F(AutodropTest, a_changed_interval_applies_from_the_last_check) {
	{
		Lock l(manager->cs);
		EXPECT_TRUE(manager->autodropDue(10000));
	}
	set(SettingsManager::AUTODROP_INTERVAL, 3);
	Lock l(manager->cs);
	EXPECT_FALSE(manager->autodropDue(12000));
	EXPECT_TRUE(manager->autodropDue(13000));
}

TEST_F(AutodropTest, an_interval_below_one_is_taken_as_one_not_a_division_by_zero) {
	set(SettingsManager::AUTODROP_INTERVAL, 0);
	Lock l(manager->cs);
	EXPECT_TRUE(manager->autodropDue(1000));
	EXPECT_FALSE(manager->autodropDue(1100));
	EXPECT_TRUE(manager->autodropDue(2000));
	set(SettingsManager::AUTODROP_INTERVAL, -5);
	EXPECT_TRUE(manager->autodropDue(3000));
}

TEST_F(AutodropTest, slow_sources_are_found_after_the_elapsed_time) {
	// 10000 bytes in 20 seconds is 500 B/s, under the 1024 B/s limit.
	EXPECT_TRUE(DownloadManager::isSlowSource(30000, 10000, 29000, 10000));
	// Fast enough.
	EXPECT_FALSE(DownloadManager::isSlowSource(30000, 10000, 29000, 100000));
	// Not running for the elapsed time yet.
	EXPECT_FALSE(DownloadManager::isSlowSource(24000, 10000, 23000, 100));
	// Nothing received yet.
	EXPECT_FALSE(DownloadManager::isSlowSource(30000, 10000, 29000, 0));
	// No data for longer than the inactivity limit: the connection is stalled, not slow.
	EXPECT_FALSE(DownloadManager::isSlowSource(30000, 10000, 19000, 100));
}

TEST_F(AutodropTest, a_download_that_began_after_the_tick_was_taken_is_not_dropped) {
	// The tick is sampled by the timer thread; the download started and received its first bytes
	// before the handler ran. The elapsed time used to wrap to an enormous number, which gave a
	// speed of zero and dropped the source.
	EXPECT_FALSE(DownloadManager::isSlowSource(50000, 50004, 50004, 1000));
	EXPECT_FALSE(DownloadManager::isSlowSource(50000, 50004, 49000, 1000));
	EXPECT_FALSE(DownloadManager::isSlowSource(0, UINT64_MAX, 0, 1000));
}

TEST_F(AutodropTest, activity_after_the_tick_counts_as_just_now) {
	// A slow source that is receiving right now is slow, and is not mistaken for a stalled one.
	EXPECT_TRUE(DownloadManager::isSlowSource(30000, 10000, 30005, 10000));
	EXPECT_FALSE(DownloadManager::isSlowSource(30000, 10000, 30005, 100000));
}

TEST_F(AutodropTest, a_zero_elapsed_limit_does_not_divide_by_zero) {
	set(SettingsManager::AUTODROP_ELAPSED, 0);
	EXPECT_FALSE(DownloadManager::isSlowSource(30000, 30000, 30000, 100));
	EXPECT_FALSE(DownloadManager::isSlowSource(30000, 30001, 30000, 100));
	EXPECT_TRUE(DownloadManager::isSlowSource(30000, 29000, 30000, 100));
}
