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

#ifndef DCPLUSPLUS_DCPP_WEB_ORDERED_TASKS_H
#define DCPLUSPLUS_DCPP_WEB_ORDERED_TASKS_H

#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>

namespace dcpp {
namespace web {

/**
 * Tasks that run one at a time, in the order they were posted, on the server's worker threads.
 *
 * What the client reports (a chat message, a search result) arrives on the thread of the hub or of the
 * network. A hook may keep that waiting for as long as its timeout, so the web side doesn't ask the hook
 * there: it posts the work here, and the thread that reported goes on at once. The work of one chat (or
 * search) stays in order, which one task per thread would not do.
 *
 * Make it with std::make_shared: the queue is kept alive by the thread that runs it.
 */
class OrderedTasks : public std::enable_shared_from_this<OrderedTasks> {
public:
	/** Runs the function on another thread; false when it won't run (the server is stopping). */
	typedef std::function<bool (std::function<void ()>)> Executor;

	/** @param limit how many tasks may wait; more are refused */
	OrderedTasks(Executor executor, size_t limit) : executor(std::move(executor)), limit(limit) { }

	OrderedTasks(const OrderedTasks&) = delete;
	OrderedTasks& operator=(const OrderedTasks&) = delete;

	/**
	 * Run the task after the ones before it.
	 * @return false when it was not queued (too many are waiting); the caller does the work itself then, rather
	 * than lose it
	 */
	bool post(std::function<void ()> f) {
		bool start = false;
		{
			std::lock_guard<std::mutex> l(mutex);
			if(queue.size() >= limit) {
				return false;
			}

			queue.push_back(std::move(f));
			if(!running) {
				running = true;
				start = true;
			}
		}

		if(start && !(executor && executor([self = shared_from_this()] { self->drain(); }))) {
			// Nowhere to run (the server is stopping, where a hook answers at once): it is done here.
			drain();
		}
		return true;
	}

	/** Whether nothing is queued or running. */
	bool idle() const {
		std::lock_guard<std::mutex> l(mutex);
		return !running && queue.empty();
	}

private:
	void drain() {
		for(;;) {
			std::function<void ()> f;
			{
				std::lock_guard<std::mutex> l(mutex);
				if(queue.empty()) {
					running = false;
					return;
				}

				f = std::move(queue.front());
				queue.pop_front();
			}

			try {
				f();
			} catch(...) {
				// One failed task doesn't stop the ones after it.
			}
		}
	}

	const Executor executor;
	const size_t limit;

	mutable std::mutex mutex;
	std::deque<std::function<void ()>> queue;
	bool running = false;
};

}
}

#endif
