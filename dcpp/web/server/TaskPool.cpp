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
#include <dcpp/web/server/TaskPool.h>

namespace dcpp {
namespace web {

void TaskPool::start(size_t threads) {
	std::lock_guard<std::mutex> l(mutex);
	if(started) {
		return;
	}
	started = true;
	stopping = false;
	if(threads == 0) {
		threads = 1;
	}
	for(size_t i = 0; i < threads; ++i) {
		workers.emplace_back(new Worker(*this));
		workers.back()->start();
	}
}

void TaskPool::stop() {
	std::vector<std::unique_ptr<Worker>> toJoin;
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!started) {
			return;
		}
		stopping = true;
		queue.clear();
		toJoin.swap(workers);
	}

	wake.notify_all();
	for(auto& w: toJoin) {
		w->join();
	}

	std::lock_guard<std::mutex> l(mutex);
	started = false;
	stopping = false;
}

bool TaskPool::post(Task task) {
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!started || stopping || queue.size() >= maxQueued) {
			return false;
		}
		queue.push_back(std::move(task));
	}
	wake.notify_one();
	return true;
}

size_t TaskPool::pending() const {
	std::lock_guard<std::mutex> l(mutex);
	return queue.size();
}

bool TaskPool::running() const {
	std::lock_guard<std::mutex> l(mutex);
	return started && !stopping;
}

int TaskPool::Worker::run() {
	for(;;) {
		Task task;
		{
			std::unique_lock<std::mutex> l(pool.mutex);
			pool.wake.wait(l, [this] { return pool.stopping || !pool.queue.empty(); });
			if(pool.stopping) {
				return 0;
			}
			task = std::move(pool.queue.front());
			pool.queue.pop_front();
		}

		try {
			task();
		} catch(const std::exception& e) {
			dcdebug("Web task failed: %s\n", e.what());
		} catch(...) {
			dcdebug("Web task failed with an unknown exception\n");
		}
	}
}

}
}
