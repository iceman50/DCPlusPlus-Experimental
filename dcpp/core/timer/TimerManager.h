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

#ifndef DCPLUSPLUS_DCPP_TIMER_MANAGER_H
#define DCPLUSPLUS_DCPP_TIMER_MANAGER_H

#include <dcpp/core/thread/Thread.h>
#include <dcpp/core/Speaker.h>
#include <dcpp/core/Singleton.h>

#include <chrono>
#include <condition_variable>
#include <mutex>

#ifndef _WIN32
#include <sys/time.h>
#endif

namespace dcpp {

class TimerManagerListener {
public:
	virtual ~TimerManagerListener() { }
	template<int I>	struct X { enum { TYPE = I }; };

	typedef X<0> Second;
	typedef X<1> Minute;

	virtual void on(Second, uint64_t) noexcept { }
	virtual void on(Minute, uint64_t) noexcept { }
};

/**
 * The schedule behind TimerManager's Second and Minute events, kept apart from the thread and the
 * clock so it can be checked with made-up times.
 *
 * Seconds run on a fixed one second grid, so a slow wake-up doesn't push later ones back. Minutes
 * have their own sixty second deadline rather than counting Seconds, so a stall delays them by the
 * stall and no more. Falling a full interval or more behind (a suspended machine, a listener that
 * blocked) skips the missed events and resumes one interval from now: a catch-up burst would hand
 * listeners that refill a budget every Second several refills with no time between them.
 */
class TimerSchedule {
public:
	typedef std::chrono::steady_clock::time_point time_point;

	struct Due {
		bool second;
		bool minute;
	};

	/** The first Second is due one second after @a start, the first Minute sixty. */
	explicit TimerSchedule(time_point start);

	/** When the thread should wake next. */
	time_point nextWake() const { return secondDue; }

	/** The thread woke at @a now. Reports what is due, and moves the schedule past it. Nothing is due on a wake-up before nextWake(). */
	Due wake(time_point now);

	/** The listeners have returned at @a now. If they overran the next deadline, resume one interval from now. */
	void settle(time_point now);

private:
	time_point secondDue;
	time_point minuteDue;
};

class TimerManager : public Speaker<TimerManagerListener>, public Singleton<TimerManager>, public Thread
{
public:
	/** Stops the timer thread and waits for it. Safe to call more than once, and before start(). */
	void shutdown();

	static time_t getTime() { return (time_t)time(NULL); }
	static uint64_t getTick();

	/**
	 * Milliseconds from @a aSince to @a aTick, or 0 if @a aSince is later. Ticks are unsigned, and one
	 * stamped by another thread after the timer sampled its tick for an event would otherwise wrap
	 * into a huge age. Use it wherever an event's tick is subtracted from something stamped elsewhere.
	 */
	static uint64_t elapsed(uint64_t aTick, uint64_t aSince) { return aTick >= aSince ? aTick - aSince : 0; }

	/** How early a wake-up may be, in milliseconds, and still count as on time. Wake-ups are never early, but each is late by a different few milliseconds. */
	static constexpr uint64_t TICK_SLACK = 1000;

	/**
	 * Whether @a aDue has been reached at @a aTick. A deadline a whole number of minutes after one
	 * Minute event is compared with the tick of a later one: with an exact comparison a wake-up a few
	 * milliseconds later than the first one's misses it, and the work waits for the next Minute, so
	 * an hourly job runs every 61 minutes. @a aSlack is how much earlier than the deadline is close enough.
	 */
	static bool reached(uint64_t aTick, uint64_t aDue, uint64_t aSlack = TICK_SLACK) { return aTick >= aDue || aDue - aTick <= aSlack; }
private:
	friend class Singleton<TimerManager>;
	std::mutex mtx;
	std::condition_variable cv;
	bool stopping = false;

	TimerManager();
	virtual ~TimerManager();

	virtual int run();
};

#define GET_TICK() TimerManager::getTick()
#define GET_TIME() TimerManager::getTime()

} // namespace dcpp

#endif // DCPLUSPLUS_DCPP_TIMER_MANAGER_H
