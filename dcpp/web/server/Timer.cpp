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
#include <dcpp/web/server/Timer.h>

#include <vector>

namespace dcpp {
namespace web {

TimerService::TimerService(RunF f) : runF(std::move(f)) { }

TimerService::~TimerService() {
	stop();
}

void TimerService::start() {
	std::lock_guard<std::mutex> l(mutex);
	if(clockThread) {
		return;
	}

	stopping = false;
	clockThread.reset(new Clock(*this));
	clockThread->start();
}

void TimerService::stop() {
	std::unique_ptr<Clock> toJoin;
	{
		std::lock_guard<std::mutex> l(mutex);
		stopping = true;
		toJoin = std::move(clockThread);
	}

	cv.notify_all();
	idleCv.notify_all();
	if(toJoin) {
		toJoin->join();
	}
}

std::shared_ptr<Timer> TimerService::create(std::function<void ()> callback, uint32_t intervalMs) {
	std::shared_ptr<Timer> timer(new Timer(*this, std::move(callback), intervalMs));
	std::lock_guard<std::mutex> l(mutex);
	// Timers that are gone are dropped from the list when it grows.
	timers.remove_if([](const std::weak_ptr<Timer>& t) { return t.expired(); });
	timers.push_back(timer);
	return timer;
}

void TimerService::wake() {
	cv.notify_all();
}

int TimerService::Clock::run() {
	std::unique_lock<std::mutex> l(service.mutex);
	while(!service.stopping) {
		// The next time something is due, among the timers that are ticking and not busy.
		bool any = false;
		clock::time_point next;
		for(auto& w: service.timers) {
			auto t = w.lock();
			if(t && t->running && !t->executing && (!any || t->due < next)) {
				next = t->due;
				any = true;
			}
		}

		if(!any) {
			service.cv.wait(l);
			continue;
		}

		if(clock::now() < next) {
			service.cv.wait_until(l, next);
			continue;
		}

		// Collect what is due now; each is marked busy until its callback has run.
		std::vector<std::shared_ptr<Timer>> due;
		const auto now = clock::now();
		for(auto& w: service.timers) {
			auto t = w.lock();
			if(t && t->running && !t->executing && t->due <= now) {
				t->executing = true;
				due.push_back(t);
			}
		}

		l.unlock();
		for(auto& t: due) {
			if(!service.runF([t] { t->run(); })) {
				// No worker for it (the pool is stopping): try again at the next interval.
				std::lock_guard<std::mutex> g(service.mutex);
				t->executing = false;
				t->due = clock::now() + t->interval;
			}
		}
		l.lock();
		service.idleCv.notify_all();
	}

	return 0;
}

bool Timer::start(bool instantTick) {
	{
		std::lock_guard<std::mutex> l(service.mutex);
		if(permanentlyStopped) {
			return false;
		}

		running = true;
		due = TimerService::clock::now() + (instantTick ? std::chrono::milliseconds(0) : interval);
	}

	service.wake();
	return true;
}

void Timer::stop(bool permanent) {
	std::unique_lock<std::mutex> l(service.mutex);
	running = false;
	if(permanent) {
		permanentlyStopped = true;
		// Only a callback that has begun is waited for: one that is merely queued may be waiting for the very
		// worker that makes this call, and run() skips it from now on.
		service.idleCv.wait(l, [this] {
			return executingThread == std::thread::id() || executingThread == std::this_thread::get_id();
		});
	}
}

bool Timer::isRunning() const {
	std::lock_guard<std::mutex> l(service.mutex);
	return running;
}

void Timer::run() {
	{
		std::lock_guard<std::mutex> l(service.mutex);
		if(!running) {
			// Stopped while it was queued: what the callback uses may be gone.
			executing = false;
			return;
		}
		executingThread = std::this_thread::get_id();
	}

	try {
		callback();
	} catch(const std::exception& e) {
		dcdebug("Web timer callback failed: %s\n", e.what());
	} catch(...) {
	}

	{
		std::lock_guard<std::mutex> l(service.mutex);
		executing = false;
		executingThread = std::thread::id();
		if(running) {
			due = TimerService::clock::now() + interval;
		}
	}

	service.idleCv.notify_all();
	service.wake();
}

}
}
