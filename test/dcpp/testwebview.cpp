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

#include "testbase.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/web/api/PropertyFilter.h>
#include <dcpp/web/api/ViewTasks.h>
#include <dcpp/web/server/TaskPool.h>
#include <dcpp/web/server/Timer.h>

using namespace dcpp;
using namespace dcpp::web;
using std::string;

namespace {

struct Row {
	string name;
	double size;
	double age;
	double speed;
	double count;
	std::vector<string> tags;
};

enum { P_NAME, P_SIZE, P_AGE, P_SPEED, P_COUNT, P_TAGS };

const PropertyList properties = {
	{ P_NAME, "name", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ P_SIZE, "size", TYPE_SIZE, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ P_AGE, "age", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ P_SPEED, "speed", TYPE_SPEED, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ P_COUNT, "count", TYPE_NUMERIC_OTHER, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ P_TAGS, "tags", TYPE_LIST_TEXT, SERIALIZE_CUSTOM, SORT_NONE },
};

bool matches(PropertyFilter& filter, const Row& row) {
	PropertyFilter::Matcher<PropertyFilter*> m(&filter);
	return PropertyFilter::Matcher<PropertyFilter*>::match(m,
		[&](int p) { switch(p) { case P_SIZE: return row.size; case P_AGE: return row.age; case P_SPEED: return row.speed; case P_COUNT: return row.count; default: return 0.0; } },
		[&](int p) { return p == P_NAME ? row.name : string(); },
		[&](int p, const StringMatch& match, double) {
			if(p != P_TAGS) return false;
			for(const auto& t: row.tags) {
				if(t == match.pattern) return true;
			}
			return false;
		});
}

Row row(const string& name, double size = 0, double age = 0, double speed = 0, double count = 0) {
	return { name, size, age, speed, count, {} };
}

}

TEST(webview, text_filters) {
	PropertyFilter f(properties);
	EXPECT_TRUE(matches(f, row("anything"))) << "an empty filter matches everything";

	f.prepare("MOVIE night", PropertyFilter::PARTIAL, P_NAME);
	EXPECT_TRUE(matches(f, row("Friday movie NIGHT list")));
	EXPECT_FALSE(matches(f, row("movie list"))) << "every word has to be found";

	f.prepare("movie", PropertyFilter::EXACT, P_NAME);
	EXPECT_TRUE(matches(f, row("movie")));
	EXPECT_FALSE(matches(f, row("movies")));

	f.prepare("mov.e$", PropertyFilter::REGEX, P_NAME);
	EXPECT_TRUE(matches(f, row("a movie")));
	EXPECT_FALSE(matches(f, row("movies")));

	f.prepare("a*c?e", PropertyFilter::WILDCARD, P_NAME);
	EXPECT_TRUE(matches(f, row("xxABCDExx")));
	EXPECT_FALSE(matches(f, row("ace"))) << "? needs a character";
	f.prepare("1.5(x)", PropertyFilter::WILDCARD, P_NAME);
	EXPECT_TRUE(matches(f, row("v1.5(x)")));
	EXPECT_FALSE(matches(f, row("v1x5x"))) << "regular expression characters in a wildcard pattern are plain text";
	f.prepare("f?te*nuit", PropertyFilter::WILDCARD, P_NAME);
	EXPECT_TRUE(matches(f, row("La F\xC3\x8ATE de la NUIT"))) << "? is one character, however many bytes";
	EXPECT_FALSE(matches(f, row("fte de la nuit")));
	f.prepare("ab*ab*abc", PropertyFilter::WILDCARD, P_NAME);
	EXPECT_TRUE(matches(f, row("xababababcx")));
	EXPECT_FALSE(matches(f, row("abababab")));

	// Any property: only the text ones are searched for a plain pattern.
	f.prepare("movie", PropertyFilter::PARTIAL, -1);
	EXPECT_TRUE(matches(f, row("a movie")));
	EXPECT_FALSE(matches(f, row("other")));

	f.setInverse(true);
	EXPECT_FALSE(matches(f, row("a movie")));
	EXPECT_TRUE(matches(f, row("other")));
	f.setInverse(false);

	f.clear();
	EXPECT_TRUE(f.empty());
	EXPECT_TRUE(matches(f, row("whatever")));
}

TEST(webview, sorting_survives_values_that_change_under_it) {
	std::vector<int> items;
	for(int i = 0; i < 1000; ++i) {
		items.push_back((i * 733) % 1000);
	}

	auto sorted = items;
	sortLiveItems(sorted, [](int a, int b) { return a < b; });
	EXPECT_TRUE(std::is_sorted(sorted.begin(), sorted.end()));
	EXPECT_EQ(999, sorted.back());

	// Equal items keep their order.
	std::vector<std::pair<int, int>> pairs { { 1, 0 }, { 0, 1 }, { 1, 2 }, { 0, 3 }, { 1, 4 } };
	sortLiveItems(pairs, [](const auto& a, const auto& b) { return a.first < b.first; });
	EXPECT_EQ((std::vector<std::pair<int, int>> { { 0, 1 }, { 0, 3 }, { 1, 0 }, { 1, 2 }, { 1, 4 } }), pairs);

	// A comparison that makes no sense gives no particular order, but nothing is lost.
	unsigned answers = 0;
	auto scrambled = items;
	sortLiveItems(scrambled, [&answers](int, int) { return (++answers % 3) != 0; });
	std::sort(scrambled.begin(), scrambled.end());
	EXPECT_EQ(sorted, scrambled);

	std::vector<int> empty;
	sortLiveItems(empty, [](int a, int b) { return a < b; });
	EXPECT_TRUE(empty.empty());
}

TEST(webview, bad_patterns_are_refused) {
	PropertyFilter f(properties);
	EXPECT_THROW(f.prepare("([", PropertyFilter::REGEX, P_NAME), std::invalid_argument);
	EXPECT_TRUE(f.empty()) << "a refused pattern leaves nothing to match";
	EXPECT_THROW(f.prepare(string(PropertyFilter::maxRegexLength + 1, 'a'), PropertyFilter::REGEX, P_NAME), std::invalid_argument);
	EXPECT_THROW(f.prepare("x", 7, P_NAME), std::invalid_argument);
	EXPECT_THROW(f.prepare("x", -1, P_NAME), std::invalid_argument);
	// A property index that doesn't exist means "any".
	EXPECT_NO_THROW(f.prepare("x", PropertyFilter::PARTIAL, 99));
}

TEST(webview, patterns_are_safe_with_text_from_others) {
	// Another user chooses how long a description is: matching it must not overflow the stack.
	const string longText(100000, 'a');

	PropertyFilter f(properties);
	for(const auto pattern: { "a.*b", "(a+)+b", "(a|a)*b" }) {
		f.prepare(pattern, PropertyFilter::REGEX, P_NAME);
		EXPECT_FALSE(matches(f, row(longText))) << pattern;
	}

	f.prepare("a*a*a*b", PropertyFilter::WILDCARD, P_NAME);
	EXPECT_FALSE(matches(f, row(longText)));
	EXPECT_TRUE(matches(f, row(longText + "b")));

	// Repeats are copied inside the engine.
	for(const auto pattern: { "(){30000}", "(a?){3000}", "((a{20}){20}){20}", "x[{]y{100000}" }) {
		EXPECT_THROW(f.prepare(pattern, PropertyFilter::REGEX, P_NAME), std::invalid_argument) << pattern;
		EXPECT_TRUE(f.empty());
	}
	EXPECT_NO_THROW(f.prepare("([0-9]{1,3}\\.){3}[0-9]{1,3}", PropertyFilter::REGEX, P_NAME));
	EXPECT_TRUE(matches(f, row("host 192.168.0.1")));

	// Back references would need the backtracking engine.
	EXPECT_THROW(f.prepare("(a)\\1", PropertyFilter::REGEX, P_NAME), std::invalid_argument);
}

TEST(webview, numeric_filters_with_units) {
	PropertyFilter f(properties);

	f.prepare(">=10MiB", PropertyFilter::PARTIAL, P_SIZE);
	EXPECT_TRUE(matches(f, row("a", 10 * 1048576.0)));
	EXPECT_FALSE(matches(f, row("a", 10 * 1048576.0 - 1)));

	f.prepare("<1KB", PropertyFilter::PARTIAL, P_SIZE);
	EXPECT_TRUE(matches(f, row("a", 999)));
	EXPECT_FALSE(matches(f, row("a", 1000)));

	f.prepare("==5", PropertyFilter::PARTIAL, P_COUNT);
	EXPECT_TRUE(matches(f, row("a", 0, 0, 0, 5)));
	f.prepare("!=5", PropertyFilter::PARTIAL, P_COUNT);
	EXPECT_FALSE(matches(f, row("a", 0, 0, 0, 5)));
	EXPECT_TRUE(matches(f, row("a", 0, 0, 0, 6)));

	f.prepare(">8mbit", PropertyFilter::PARTIAL, P_SPEED);
	EXPECT_TRUE(matches(f, row("a", 0, 0, 1000001)));
	EXPECT_FALSE(matches(f, row("a", 0, 0, 1000000)));

	// A time is a point in time: "older than 2 days" is a time before now - 2 days.
	const double now = static_cast<double>(GET_TIME());
	f.prepare(">2d", PropertyFilter::PARTIAL, P_AGE);
	EXPECT_TRUE(matches(f, row("a", 0, now - 3 * 86400)));
	EXPECT_FALSE(matches(f, row("a", 0, now - 3600)));
	f.prepare("<2h", PropertyFilter::PARTIAL, P_AGE);
	EXPECT_TRUE(matches(f, row("a", 0, now - 60)));
	EXPECT_FALSE(matches(f, row("a", 0, now - 3 * 3600)));
	f.prepare(">5min", PropertyFilter::PARTIAL, P_AGE);
	EXPECT_TRUE(matches(f, row("a", 0, now - 600)));

	// With no property given the unit tells what is meant.
	f.prepare(">1GiB", PropertyFilter::PARTIAL, -1);
	EXPECT_TRUE(matches(f, row("a", 2.0 * 1073741824)));
	EXPECT_FALSE(matches(f, row("a", 1000)));

	// A pattern that is only a unit, or shorter than one, is not a crash.
	EXPECT_NO_THROW(f.prepare(">MiB", PropertyFilter::PARTIAL, P_SIZE));
	EXPECT_NO_THROW(f.prepare(">", PropertyFilter::PARTIAL, P_SIZE));
	EXPECT_NO_THROW(f.prepare("<m", PropertyFilter::PARTIAL, -1));
}

TEST(webview, list_properties_use_the_custom_matcher) {
	PropertyFilter f(properties);
	f.prepare("music", PropertyFilter::PARTIAL, P_TAGS);
	Row r = row("a");
	r.tags = { "video", "music" };
	EXPECT_TRUE(matches(f, r));
	r.tags = { "video" };
	EXPECT_FALSE(matches(f, r));
}

TEST(webview, filter_ids_are_unique) {
	PropertyFilter a(properties), b(properties);
	EXPECT_NE(a.getId(), b.getId());
}

namespace {

TaskPool& pool() {
	static TaskPool p;
	if(!p.running()) {
		p.start(4);
	}
	return p;
}

void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

}

TEST(webtimer, ticks_repeatedly_and_stops) {
	TimerService service([](std::function<void ()> f) { return pool().post(std::move(f)); });
	service.start();
	std::atomic<int> ticks { 0 };
	auto timer = service.create([&] { ++ticks; }, 10);
	EXPECT_FALSE(timer->isRunning());
	EXPECT_EQ(0, ticks);

	ASSERT_TRUE(timer->start(true));
	EXPECT_TRUE(timer->isRunning());
	for(int i = 0; i < 400 && ticks < 5; ++i) sleepMs(5);
	EXPECT_GE(ticks, 5);

	timer->stop(false);
	EXPECT_FALSE(timer->isRunning());
	sleepMs(60);
	const int after = ticks;
	sleepMs(100);
	EXPECT_EQ(after, ticks) << "no ticks once stopped";

	// It can be started again, and a permanent stop is permanent.
	ASSERT_TRUE(timer->start(false));
	for(int i = 0; i < 400 && ticks == after; ++i) sleepMs(5);
	EXPECT_GT(ticks, after);
	timer->stop(true);
	EXPECT_FALSE(timer->start(true));
	service.stop();
}

TEST(webtimer, callbacks_do_not_overlap_and_the_final_stop_waits) {
	TimerService service([](std::function<void ()> f) { return pool().post(std::move(f)); });
	service.start();
	std::atomic<int> inside { 0 };
	std::atomic<int> overlapped { 0 };
	std::atomic<int> started { 0 };
	std::atomic<bool> finished { false };
	auto timer = service.create([&] {
		if(++inside > 1) ++overlapped;
		++started;
		sleepMs(50);
		--inside;
	}, 1);
	timer->start(true);
	for(int i = 0; i < 400 && started < 2; ++i) sleepMs(5);
	EXPECT_GE(started, 2);

	// stop(true) returns only when the running callback is over.
	timer->stop(true);
	EXPECT_EQ(0, inside);
	EXPECT_EQ(0, overlapped);
	const int count = started;
	sleepMs(80);
	EXPECT_EQ(count, started);
	(void)finished;
	service.stop();
}

TEST(webtimer, a_callback_can_stop_its_own_timer_for_good) {
	TimerService service([](std::function<void ()> f) { return pool().post(std::move(f)); });
	service.start();
	std::atomic<int> ticks { 0 };
	std::shared_ptr<Timer> timer;
	timer = service.create([&] {
		++ticks;
		timer->stop(true);
	}, 5);
	timer->start(true);
	for(int i = 0; i < 400 && ticks == 0; ++i) sleepMs(5);
	sleepMs(50);
	EXPECT_EQ(1, ticks);
	timer.reset();
	service.stop();
}

TEST(webtimer, a_queued_callback_is_neither_waited_for_nor_run) {
	// A worker that is busy: what the clock hands over waits here.
	std::mutex lock;
	std::vector<std::function<void ()>> queued;
	TimerService service([&](std::function<void ()> f) {
		std::lock_guard<std::mutex> l(lock);
		queued.push_back(std::move(f));
		return true;
	});
	service.start();
	std::atomic<int> ticks { 0 };
	auto timer = service.create([&] { ++ticks; }, 1);
	timer->start(true);
	for(int i = 0; i < 400; ++i) {
		{
			std::lock_guard<std::mutex> l(lock);
			if(!queued.empty()) break;
		}
		sleepMs(5);
	}

	// The busy worker itself may be the one stopping the timer (a client signing out): this must return.
	timer->stop(true);
	timer.reset();

	std::lock_guard<std::mutex> l(lock);
	ASSERT_EQ(1u, queued.size());
	queued.front()();
	EXPECT_EQ(0, ticks);
	queued.clear();
	service.stop();
}

TEST(webtimer, stopping_the_service_releases_waiters) {
	// The pool is not running, so the callback is never queued and the timer stays "busy".
	TaskPool idle;
	TimerService service([&](std::function<void ()> f) { return idle.post(std::move(f)); });
	service.start();
	auto timer = service.create([] { }, 1);
	timer->start(true);
	sleepMs(30);
	std::thread stopper([&] { sleepMs(50); service.stop(); });
	timer->stop(true);
	stopper.join();
}
