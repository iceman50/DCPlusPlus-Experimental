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

#ifndef DCPLUSPLUS_DCPP_WEB_TIMER_H
#define DCPLUSPLUS_DCPP_WEB_TIMER_H

#include <dcpp/core/thread/Thread.h>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <thread>

namespace dcpp {
namespace web {

class Timer;

/**
 * Runs timers: one thread keeps the time and hands each due callback to a worker, so a slow callback
 * doesn't delay the others. A timer's callbacks never overlap.
 */
class TimerService {
public:
	/** Runs a function on a worker; false when it can't be queued. */
	typedef std::function<bool (std::function<void ()>)> RunF;

	explicit TimerService(RunF runF);
	~TimerService();

	TimerService(const TimerService&) = delete;
	TimerService& operator=(const TimerService&) = delete;

	/** Start the clock thread. */
	void start();
	/** Stop it. Timers stay but nothing fires until start(); anything waiting for a callback is released. */
	void stop();

	/** A timer that isn't running yet; see Timer::start. */
	std::shared_ptr<Timer> create(std::function<void ()> callback, uint32_t intervalMs);

private:
	friend class Timer;
	typedef std::chrono::steady_clock clock;

	class Clock : public Thread {
	public:
		explicit Clock(TimerService& service) : service(service) { }
		int run() override;
	private:
		TimerService& service;
	};

	void wake();
	void runDue();

	RunF runF;
	std::mutex mutex;
	std::condition_variable cv;
	std::condition_variable idleCv;
	std::list<std::weak_ptr<Timer>> timers;
	std::unique_ptr<Clock> clockThread;
	bool stopping = true;
};

class Timer : public std::enable_shared_from_this<Timer> {
public:
	/*
	 * The destructor does nothing on purpose: the clock thread can hold the last reference while it holds the
	 * service's lock. Whoever owns a callback's data calls stop(true) before letting go of it.
	 */
	Timer(const Timer&) = delete;
	Timer& operator=(const Timer&) = delete;

	/** Begin ticking; with instantTick the first callback is due right away. False after a permanent stop. */
	bool start(bool instantTick);
	/**
	 * Stop ticking. With permanent the timer can't be started again, and the call waits for a callback that
	 * is running (unless it is made from that callback). A callback still waiting for a worker is not waited
	 * for and will not be run.
	 */
	void stop(bool permanent);
	bool isRunning() const;

private:
	friend class TimerService;
	Timer(TimerService& service, std::function<void ()> callback, uint32_t intervalMs) :
		service(service), callback(std::move(callback)), interval(std::chrono::milliseconds(intervalMs)) { }

	void run();

	TimerService& service;
	const std::function<void ()> callback;
	const std::chrono::milliseconds interval;

	// Guarded by the service's mutex.
	bool running = false;
	bool permanentlyStopped = false;
	bool executing = false;
	std::thread::id executingThread;
	TimerService::clock::time_point due;
};

}
}

#endif
