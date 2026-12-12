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
#include <dcpp/core/thread/Thread.h>

#include <dcpp/core/header/format.h>

#include <openssl/crypto.h>

namespace dcpp {

void Thread::releaseThreadState() noexcept {
	// Safe on a thread that never used OpenSSL, and before OpenSSL is set up or after it is cleaned up.
	OPENSSL_thread_stop();
}

#ifdef _WIN32
DWORD WINAPI Thread::starter(void* p) {
	static_cast<Thread*>(p)->run();
	// The object may be gone now: a thread can end by deleting itself.
	releaseThreadState();
	return 0;
}

void Thread::start() {
	join();
	if( (threadHandle = CreateThread(NULL, 0, &starter, this, 0, &threadId)) == NULL) {
		throw ThreadException(_("Unable to create thread"));
	}
}

#else
void* Thread::starter(void* p) {
	static_cast<Thread*>(p)->run();
	releaseThreadState();
	return NULL;
}

void Thread::start() {
	join();
	if(pthread_create(&threadHandle, NULL, &starter, this) != 0) {
		throw ThreadException(_("Unable to create thread"));
	}
}
#endif

} // namespace dcpp
