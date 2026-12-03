/*
 * Copyright (C) 2026 iceman50
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef DCPLUSPLUS_DCPP_PROTECTED_IPS_H
#define DCPLUSPLUS_DCPP_PROTECTED_IPS_H

#include <dcpp/core/header/typedefs.h>

#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

namespace dcpp {

/**
 * Public addresses a hub must not be able to make this client connect to (hub list servers, which
 * would otherwise be flooded by a hub that points search results at them). The addresses are looked
 * up on a worker thread: a name lookup can take seconds, and the timer thread that asks for the
 * refresh also delivers every other client's Second and Minute events.
 *
 * Safe to use from any thread; refreshIfDue() is meant to be called from one thread at a time.
 */
class ProtectedIps {
public:
	typedef std::function<string(const string&)> Resolver;

	enum : uint64_t {
		REFRESH_INTERVAL = 24ULL * 3600 * 1000, ///< ms between lookups once one has found addresses
		RETRY_INTERVAL = 5ULL * 60 * 1000       ///< ms before looking again after one found none
	};

	/** @param hosts names to protect; @param resolver turns a name into an IPv4 address, or an empty string. */
	ProtectedIps(StringList hosts, Resolver resolver);
	~ProtectedIps();

	ProtectedIps(const ProtectedIps&) = delete;
	ProtectedIps& operator=(const ProtectedIps&) = delete;

	/** Whether @a ip is a protected address. An empty address (a failed lookup elsewhere) never is. */
	bool contains(const string& ip) const;

	/** Starts a lookup if none is running and the last one is old enough (or never ran). @return whether one started. */
	bool refreshIfDue(uint64_t tick);

	/** Waits for a running lookup to finish. */
	void wait();

private:
	void resolve();

	mutable std::mutex mtx;
	const StringList hosts;
	const Resolver resolver;
	StringList ips;
	bool requested = false;
	bool resolving = false;
	bool lastFound = false;
	uint64_t lastRequest = 0;
	std::thread worker;
};

} // namespace dcpp

#endif // DCPLUSPLUS_DCPP_PROTECTED_IPS_H
