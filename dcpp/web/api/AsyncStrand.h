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

#ifndef DCPLUSPLUS_DCPP_WEB_ASYNC_STRAND_H
#define DCPLUSPLUS_DCPP_WEB_ASYNC_STRAND_H

#include <dcpp/web/api/ApiModule.h>

#include <deque>
#include <functional>
#include <mutex>

namespace dcpp {
namespace web {

/**
 * Runs a module's work on the workers one piece after the other, in the order it was given. Events that
 * come from core threads (chat messages, for one) must reach the client in order, which separate
 * addAsyncTask calls don't promise because the workers run side by side.
 *
 * It must be a member of the module it works for.
 */
class AsyncStrand {
public:
	explicit AsyncStrand(ApiModule& module) : module(module) { }

	AsyncStrand(const AsyncStrand&) = delete;
	AsyncStrand& operator=(const AsyncStrand&) = delete;

	void post(std::function<void ()> f) {
		{
			std::lock_guard<std::mutex> l(mutex);
			queue.push_back(std::move(f));
			if(running) {
				return;
			}
			running = true;
		}

		module.addAsyncTask([this] { drain(); });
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
				// One failed event doesn't stop the ones after it.
			}
		}
	}

	ApiModule& module;
	std::mutex mutex;
	std::deque<std::function<void ()>> queue;
	bool running = false;
};

}
}

#endif
