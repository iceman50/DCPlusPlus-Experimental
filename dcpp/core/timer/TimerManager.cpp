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
#include <dcpp/core/timer/TimerManager.h>

#include <chrono>

namespace dcpp {

namespace {

const std::chrono::seconds SECOND_INTERVAL(1);
const std::chrono::seconds MINUTE_INTERVAL(60);

}

TimerSchedule::TimerSchedule(time_point start) :
	secondDue(start + SECOND_INTERVAL),
	minuteDue(start + MINUTE_INTERVAL)
{
}

TimerSchedule::Due TimerSchedule::wake(time_point now) {
	Due due = { false, false };
	if(now < secondDue) {
		return due;
	}

	due.second = true;
	secondDue += SECOND_INTERVAL;

	if(now >= minuteDue) {
		due.minute = true;
		minuteDue += MINUTE_INTERVAL;
	}

	settle(now);
	return due;
}

void TimerSchedule::settle(time_point now) {
	if(secondDue <= now) {
		secondDue = now + SECOND_INTERVAL;
	}
	if(minuteDue <= now) {
		minuteDue = now + MINUTE_INTERVAL;
	}
}

TimerManager::TimerManager() {
}

TimerManager::~TimerManager() {
	// A timer thread still running would use the members below once they are gone.
	shutdown();
	dcassert(listeners.size() == 0);
}

void TimerManager::shutdown() {
	{
		std::lock_guard<std::mutex> l(mtx);
		stopping = true;
	}
	cv.notify_all();
	join();
}

int TimerManager::run() {
	TimerSchedule schedule(std::chrono::steady_clock::now());

	std::unique_lock<std::mutex> l(mtx);
	while(!stopping) {
		if(cv.wait_until(l, schedule.nextWake(), [this] { return stopping; })) {
			break;
		}

		const auto due = schedule.wake(std::chrono::steady_clock::now());
		if(!due.second) {
			// Woken before the deadline; wait out the rest of it.
			continue;
		}

		const uint64_t t = getTick();

		// Listeners run without the lock so shutdown() is never held up waiting to set the flag.
		l.unlock();
		fire(TimerManagerListener::Second(), t);
		if(due.minute) {
			fire(TimerManagerListener::Minute(), t);
		}
		schedule.settle(std::chrono::steady_clock::now());
		l.lock();
	}

	dcdebug("TimerManager done\n");
	return 0;
}

uint64_t TimerManager::getTick() {
	static const auto start = std::chrono::steady_clock::now();
	return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now() - start).count());
}

} // namespace dcpp
