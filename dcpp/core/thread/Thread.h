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

#ifndef DCPLUSPLUS_DCPP_THREAD_H
#define DCPLUSPLUS_DCPP_THREAD_H

#ifdef _WIN32
#include <dcpp/core/header/w.h>
#else
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <cstdint>
#include <dcpp/core/classes/Exception.h>

namespace dcpp {

STANDARD_EXCEPTION(ThreadException);

class Thread
{
public:
	Thread(const Thread&) = delete;
	Thread& operator=(const Thread&) = delete;

#ifdef _WIN32
	enum Priority {
		IDLE = THREAD_PRIORITY_IDLE,
		LOW = THREAD_PRIORITY_BELOW_NORMAL,
		NORMAL = THREAD_PRIORITY_NORMAL,
		HIGH = THREAD_PRIORITY_ABOVE_NORMAL
	};

	Thread() : threadHandle(INVALID_HANDLE_VALUE), threadId(0) { }
	virtual ~Thread() {
		if(threadHandle != INVALID_HANDLE_VALUE)
			CloseHandle(threadHandle);
	}

	void start();
	void join() {
		if(threadHandle == INVALID_HANDLE_VALUE) {
			return;
		}

		WaitForSingleObject(threadHandle, INFINITE);
		CloseHandle(threadHandle);
		threadHandle = INVALID_HANDLE_VALUE;
	}

	void setThreadPriority(Priority p) { ::SetThreadPriority(threadHandle, p); }

	static void sleep(uint32_t millis) { ::Sleep(millis); }
	static void yield() { ::Sleep(0); }

#else

	enum Priority {
		IDLE = 1,
		LOW = 1,
		NORMAL = 0,
		HIGH = -1
	};
	Thread() : threadHandle(0) { }
	virtual ~Thread() {
		if(threadHandle != 0) {
			pthread_detach(threadHandle);
		}
	}
	void start();
	void join() {
		if (threadHandle) {
			pthread_join(threadHandle, 0);
			threadHandle = 0;
		}
	}

	void setThreadPriority(Priority p) { setpriority(PRIO_PROCESS, 0, p); }
	static void sleep(uint32_t millis) { ::usleep(millis*1000); }
	static void yield() { ::sched_yield(); }
#endif

	/**
	 * Free what libraries keep for the calling thread: OpenSSL's per-thread state (error queue, random
	 * generators), which a static build on Windows never frees by itself. Runs when a Thread's run() returns;
	 * a thread started some other way that may use TLS calls it as its last step.
	 */
	static void releaseThreadState() noexcept;

	/** Calls releaseThreadState() when it goes out of scope: the first local of a thread function, so it goes last. */
	struct ThreadStateRelease {
		ThreadStateRelease() = default;
		ThreadStateRelease(const ThreadStateRelease&) = delete;
		ThreadStateRelease& operator=(const ThreadStateRelease&) = delete;
		~ThreadStateRelease() { releaseThreadState(); }
	};

protected:
	virtual int run() = 0;

#ifdef _WIN32
	HANDLE threadHandle;
	DWORD threadId;
	static DWORD WINAPI starter(void* p);
#else
	pthread_t threadHandle;
	static void* starter(void* p);
#endif
};

} // namespace dcpp

#endif // !defined(THREAD_H)
