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

#ifndef DCPLUSPLUS_DCPP_WEB_TASK_POOL_H
#define DCPLUSPLUS_DCPP_WEB_TASK_POOL_H

#include <dcpp/core/thread/Thread.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace dcpp {
namespace web {

/**
 * A fixed set of threads that run queued functions. The web API uses it for work that may take a
 * while or take other locks (WebSocket requests, deferred answers, events), so that a connection
 * thread, or a hub thread that raised an event, is never held up by it.
 */
class TaskPool {
public:
	typedef std::function<void ()> Task;

	TaskPool() = default;
	~TaskPool() { stop(); }
	TaskPool(const TaskPool&) = delete;
	TaskPool& operator=(const TaskPool&) = delete;

	/** Start the threads; does nothing when already started. */
	void start(size_t threads);
	/**
	 * Finish the task each thread runs, drop the queue, and join the threads. Safe to repeat.
	 * Never call it from one of the pool's own tasks: a thread can't join itself.
	 */
	void stop();

	/** Queue a task. Returns false when the pool is stopped or the queue is full (the task is not kept). */
	bool post(Task task);

	size_t pending() const;
	bool running() const;

	/** The most tasks held at once: beyond this a producer is outrunning the pool and gets false from post(). */
	static constexpr size_t maxQueued = 100000;

private:
	class Worker : public Thread {
	public:
		explicit Worker(TaskPool& pool) : pool(pool) { }
		int run() override;
	private:
		TaskPool& pool;
	};

	mutable std::mutex mutex;
	std::condition_variable wake;
	std::deque<Task> queue;
	std::vector<std::unique_ptr<Worker>> workers;
	bool stopping = false;
	bool started = false;
};

}
}

#endif
