// Copyright (C) 2026 iceman50
#include "testbase.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include <dcpp/core/timer/TimerManager.h>

using namespace dcpp;
using namespace std::chrono_literals;

namespace {

typedef TimerSchedule::time_point time_point;

const time_point START = time_point() + 1000s;

time_point at(std::chrono::milliseconds offset) { return START + offset; }

// Drives a schedule the way TimerManager::run does, with a made-up clock, and records when events came.
struct Drive {
	Drive() : schedule(START) { }

	// The thread sleeps to nextWake() (plus @a lateness), runs the listeners for @a cost, then settles.
	TimerSchedule::Due step(std::chrono::milliseconds lateness = 0ms, std::chrono::milliseconds cost = 0ms) {
		const auto now = std::max(schedule.nextWake() + lateness, clock);
		const auto due = schedule.wake(now);
		if(due.second) {
			seconds.push_back(now);
			if(due.minute) {
				minutes.push_back(now);
			}
			clock = now + cost;
			schedule.settle(clock);
		} else {
			clock = now;
		}
		return due;
	}

	TimerSchedule schedule;
	time_point clock = START;
	std::vector<time_point> seconds, minutes;
};

std::vector<long long> gaps(const std::vector<time_point>& events) {
	std::vector<long long> result;
	for(size_t i = 1; i < events.size(); ++i) {
		result.push_back(std::chrono::duration_cast<std::chrono::milliseconds>(events[i] - events[i - 1]).count());
	}
	return result;
}

}

TEST(TimerScheduleTest, first_second_is_due_after_one_second) {
	TimerSchedule schedule(START);
	EXPECT_EQ(at(1000ms), schedule.nextWake());
	EXPECT_FALSE(schedule.wake(at(999ms)).second);
	EXPECT_EQ(at(1000ms), schedule.nextWake()) << "a wake-up that is too early must not move the schedule";
	EXPECT_TRUE(schedule.wake(at(1000ms)).second);
	EXPECT_EQ(at(2000ms), schedule.nextWake());
}

TEST(TimerScheduleTest, minute_comes_with_the_sixtieth_second_not_the_sixty_first) {
	Drive drive;
	for(int i = 1; i <= 59; ++i) {
		const auto due = drive.step();
		EXPECT_TRUE(due.second);
		EXPECT_FALSE(due.minute) << "second " << i;
	}
	const auto due = drive.step();
	EXPECT_TRUE(due.second);
	EXPECT_TRUE(due.minute);
	ASSERT_EQ(1U, drive.minutes.size());
	EXPECT_EQ(at(60000ms), drive.minutes[0]);
}

TEST(TimerScheduleTest, minutes_are_sixty_seconds_apart) {
	Drive drive;
	for(int i = 0; i < 600; ++i) {
		drive.step();
	}
	ASSERT_EQ(10U, drive.minutes.size());
	for(auto gap: gaps(drive.minutes)) {
		EXPECT_EQ(60000, gap);
	}
	for(auto gap: gaps(drive.seconds)) {
		EXPECT_EQ(1000, gap);
	}
}

TEST(TimerScheduleTest, late_wakeups_do_not_drift_the_grid) {
	Drive drive;
	// Windows timers are up to about 16 ms late and the lateness varies from wake-up to wake-up.
	const std::chrono::milliseconds lateness[] = { 3ms, 15ms, 0ms, 9ms, 16ms };
	for(int i = 0; i < 300; ++i) {
		drive.step(lateness[i % 5]);
	}
	ASSERT_EQ(300U, drive.seconds.size());
	// Every event stays within its own lateness of the nominal grid: nothing accumulated.
	for(size_t i = 0; i < drive.seconds.size(); ++i) {
		const auto offset = drive.seconds[i] - at(std::chrono::milliseconds(1000 * (i + 1)));
		EXPECT_EQ(lateness[i % 5], std::chrono::duration_cast<std::chrono::milliseconds>(offset)) << i;
	}
	ASSERT_EQ(5U, drive.minutes.size());
	for(size_t i = 0; i < drive.minutes.size(); ++i) {
		EXPECT_EQ(at(std::chrono::milliseconds(60000 * (i + 1))) + lateness[(60 * (i + 1) - 1) % 5], drive.minutes[i]);
	}
}

TEST(TimerScheduleTest, a_late_minute_does_not_push_the_next_one_back) {
	Drive drive;
	for(int i = 0; i < 59; ++i) {
		drive.step();
	}
	EXPECT_TRUE(drive.step(700ms).minute);
	for(int i = 0; i < 59; ++i) {
		drive.step();
	}
	// The next minute is still due 60 seconds after the first was due, not after it actually fired.
	const auto due = drive.step();
	EXPECT_TRUE(due.minute);
	ASSERT_EQ(2U, drive.minutes.size());
	EXPECT_EQ(at(120000ms), drive.minutes[1]);
}

TEST(TimerScheduleTest, a_long_stall_gives_one_second_not_a_burst) {
	Drive drive;
	for(int i = 0; i < 5; ++i) {
		drive.step();
	}
	// The machine is suspended for ten seconds.
	drive.step(10s);
	for(int i = 0; i < 4; ++i) {
		drive.step();
	}
	const auto g = gaps(drive.seconds);
	ASSERT_EQ(9U, g.size());
	for(size_t i = 0; i < g.size(); ++i) {
		EXPECT_GE(g[i], 1000) << "gap " << i << " is shorter than a second";
	}
	EXPECT_EQ(11000, g[4]);
	EXPECT_EQ(1000, g[5]) << "the second after the stall comes one second later, with no immediate repeat";
}

TEST(TimerScheduleTest, a_stall_at_the_wake_gives_no_immediate_repeat) {
	TimerSchedule schedule(START);
	EXPECT_TRUE(schedule.wake(at(10500ms)).second);
	EXPECT_EQ(at(11500ms), schedule.nextWake());
	EXPECT_FALSE(schedule.wake(at(10500ms)).second);
	EXPECT_FALSE(schedule.wake(at(11499ms)).second);
	EXPECT_TRUE(schedule.wake(at(11500ms)).second);
}

TEST(TimerScheduleTest, slow_listeners_do_not_cause_catch_up_bursts) {
	Drive drive;
	for(int i = 0; i < 4; ++i) {
		drive.step();
	}
	// Listeners take 3.5 seconds on the fifth event, 1.5 seconds on the next, then behave.
	drive.step(0ms, 3500ms);
	drive.step(0ms, 1500ms);
	for(int i = 0; i < 4; ++i) {
		drive.step();
	}
	for(auto gap: gaps(drive.seconds)) {
		EXPECT_GE(gap, 1000);
	}
}

TEST(TimerScheduleTest, listeners_that_take_less_than_a_second_keep_the_grid) {
	Drive drive;
	for(int i = 0; i < 20; ++i) {
		drive.step(0ms, 900ms);
	}
	for(auto gap: gaps(drive.seconds)) {
		EXPECT_EQ(1000, gap);
	}
}

TEST(TimerScheduleTest, minutes_follow_time_not_the_number_of_seconds) {
	Drive drive;
	for(int i = 0; i < 30; ++i) {
		drive.step();
	}
	// Half a minute passes with no events at all (suspend), then the clock resumes.
	drive.step(100s);
	// The first Second after the stall also carries the Minute that fell due during it.
	ASSERT_EQ(1U, drive.minutes.size());
	EXPECT_EQ(drive.seconds.back(), drive.minutes.back());
	for(int i = 0; i < 59; ++i) {
		EXPECT_FALSE(drive.step().minute);
	}
	EXPECT_TRUE(drive.step().minute);
	ASSERT_EQ(2U, drive.minutes.size());
	EXPECT_EQ(60000, gaps(drive.minutes)[0]);
}

TEST(TimerScheduleTest, a_minute_that_is_hours_late_is_not_repeated) {
	TimerSchedule schedule(START);
	const auto first = schedule.wake(at(3600s));
	EXPECT_TRUE(first.second);
	EXPECT_TRUE(first.minute);
	EXPECT_EQ(at(3601s), schedule.nextWake());
	const auto second = schedule.wake(at(3601s));
	EXPECT_TRUE(second.second);
	EXPECT_FALSE(second.minute);
}

TEST(TimerScheduleTest, settle_changes_nothing_when_listeners_were_quick) {
	TimerSchedule schedule(START);
	schedule.wake(at(1000ms));
	schedule.settle(at(1100ms));
	EXPECT_EQ(at(2000ms), schedule.nextWake());
}

TEST(TimerElapsedTest, a_stamp_after_the_tick_is_no_time_at_all) {
	EXPECT_EQ(0U, TimerManager::elapsed(1000, 1000));
	EXPECT_EQ(0U, TimerManager::elapsed(1000, 1001));
	EXPECT_EQ(0U, TimerManager::elapsed(0, UINT64_MAX));
	EXPECT_EQ(250U, TimerManager::elapsed(1250, 1000));
	EXPECT_EQ(1000U, TimerManager::elapsed(UINT64_MAX, UINT64_MAX - 1000));
}

TEST(TimerReachedTest, a_wake_up_a_few_milliseconds_early_still_reaches_the_deadline) {
	// An hourly job stamped at one Minute event and checked at the Minute event an hour later.
	const uint64_t stamped = 5 * 60 * 1000 + 40;
	const uint64_t due = stamped + 60 * 60 * 1000;
	EXPECT_TRUE(TimerManager::reached(due, due));
	EXPECT_TRUE(TimerManager::reached(due + 1, due));
	EXPECT_TRUE(TimerManager::reached(due - 1, due));
	EXPECT_TRUE(TimerManager::reached(due - 40, due));
	EXPECT_TRUE(TimerManager::reached(due - TimerManager::TICK_SLACK, due));
}

TEST(TimerReachedTest, the_previous_minute_is_not_close_enough) {
	const uint64_t due = 3 * 60 * 1000;
	EXPECT_FALSE(TimerManager::reached(due - TimerManager::TICK_SLACK - 1, due));
	EXPECT_FALSE(TimerManager::reached(due - 60 * 1000, due));
	EXPECT_FALSE(TimerManager::reached(0, due));
}

TEST(TimerReachedTest, a_wider_slack_rounds_to_the_nearest_minute) {
	const uint64_t due = 3600 * 1000 + 20 * 1000;
	EXPECT_TRUE(TimerManager::reached(3600 * 1000, due, 30 * 1000));
	EXPECT_TRUE(TimerManager::reached(3600 * 1000 - 10 * 1000, due, 30 * 1000));
	EXPECT_FALSE(TimerManager::reached(3600 * 1000 - 11 * 1000, due, 30 * 1000));
}

TEST(TimerReachedTest, a_tick_near_the_top_of_the_range_does_not_wrap) {
	EXPECT_TRUE(TimerManager::reached(UINT64_MAX - 10, UINT64_MAX - 100));
	EXPECT_FALSE(TimerManager::reached(0, UINT64_MAX - 100));
	EXPECT_TRUE(TimerManager::reached(0, 0));
}

TEST(TimerReachedTest, minute_ticks_with_uneven_wake_up_delays_give_an_hourly_job_every_sixty_minutes) {
	// Real Minute ticks are the grid plus a different small delay each time. The job runs, ends
	// 50 ms later, and is next due an hour after that: only an exact comparison misses by a minute.
	const uint64_t delays[] = { 3, 14, 0, 31, 7, 22, 1, 15, 9, 28 };
	uint64_t stamped = 0;
	std::vector<uint64_t> runs;
	for(uint64_t minute = 1; minute <= 5 * 60; ++minute) {
		const uint64_t tick = minute * 60 * 1000 + delays[minute % 10];
		if(TimerManager::reached(tick, stamped + 60 * 60 * 1000, 30 * 1000)) {
			runs.push_back(minute);
			stamped = tick + 50;
		}
	}
	EXPECT_EQ((std::vector<uint64_t> { 60, 120, 180, 240, 300 }), runs);
}

namespace {

class SecondRecorder : public TimerManagerListener {
public:
	void on(Second, uint64_t tick) noexcept override {
		const auto now = std::chrono::steady_clock::now();
		{
			std::unique_lock<std::mutex> l(mutex);
			seconds.emplace_back(now, tick);
			cv.notify_all();
		}
		if(block.load() > 0ms && first.exchange(false)) {
			std::this_thread::sleep_for(block.load());
		}
	}

	void on(Minute, uint64_t) noexcept override { ++minutes; }

	bool waitFor(size_t count, std::chrono::milliseconds timeout) {
		std::unique_lock<std::mutex> l(mutex);
		return cv.wait_for(l, timeout, [&] { return seconds.size() >= count; });
	}

	size_t count() {
		std::lock_guard<std::mutex> l(mutex);
		return seconds.size();
	}

	std::mutex mutex;
	std::condition_variable cv;
	std::vector<std::pair<std::chrono::steady_clock::time_point, uint64_t>> seconds;
	std::atomic<int> minutes { 0 };
	std::atomic<std::chrono::milliseconds> block { 0ms };
	std::atomic<bool> first { true };
};

}

TEST(TimerManagerTest, delivers_seconds_about_a_second_apart_and_stops_promptly) {
	TimerManager::newInstance();
	SecondRecorder recorder;
	TimerManager::getInstance()->addListener(&recorder);
	TimerManager::getInstance()->start();

	EXPECT_TRUE(recorder.waitFor(3, 6s));

	const auto stopping = std::chrono::steady_clock::now();
	TimerManager::getInstance()->shutdown();
	EXPECT_LT(std::chrono::steady_clock::now() - stopping, 1s) << "shutdown must not wait out the current second";

	TimerManager::getInstance()->removeListener(&recorder);
	TimerManager::deleteInstance();

	ASSERT_GE(recorder.seconds.size(), 3U);
	for(size_t i = 1; i < recorder.seconds.size(); ++i) {
		const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(
			recorder.seconds[i].first - recorder.seconds[i - 1].first);
		EXPECT_GE(gap, 900ms);
		EXPECT_LE(gap, 2000ms);
		EXPECT_GE(recorder.seconds[i].second, recorder.seconds[i - 1].second + 900);
	}
	EXPECT_EQ(0, recorder.minutes.load());
}

TEST(TimerManagerTest, a_listener_that_blocks_does_not_cause_a_burst_afterwards) {
	TimerManager::newInstance();
	SecondRecorder recorder;
	recorder.block = 1500ms;
	TimerManager::getInstance()->addListener(&recorder);
	TimerManager::getInstance()->start();

	EXPECT_TRUE(recorder.waitFor(3, 8s));

	TimerManager::getInstance()->shutdown();
	TimerManager::getInstance()->removeListener(&recorder);
	TimerManager::deleteInstance();

	ASSERT_GE(recorder.seconds.size(), 3U);
	for(size_t i = 1; i < recorder.seconds.size(); ++i) {
		const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(
			recorder.seconds[i].first - recorder.seconds[i - 1].first);
		EXPECT_GE(gap, 900ms) << "event " << i << " came right after the one before it";
	}
}

TEST(TimerManagerTest, shutdown_is_safe_before_start_and_when_repeated) {
	TimerManager::newInstance();
	TimerManager::getInstance()->shutdown();
	TimerManager::getInstance()->shutdown();
	TimerManager::deleteInstance();

	TimerManager::newInstance();
	TimerManager::getInstance()->start();
	TimerManager::getInstance()->shutdown();
	TimerManager::getInstance()->shutdown();
	TimerManager::deleteInstance();
}

TEST(TimerManagerTest, deleting_the_manager_stops_a_running_thread) {
	TimerManager::newInstance();
	TimerManager::getInstance()->start();
	// No explicit shutdown: the destructor must not leave the thread running on destroyed members.
	TimerManager::deleteInstance();
}

TEST(TimerManagerTest, ticks_never_go_backwards) {
	uint64_t last = TimerManager::getTick();
	for(int i = 0; i < 1000; ++i) {
		const auto tick = TimerManager::getTick();
		EXPECT_GE(tick, last);
		last = tick;
	}
}
