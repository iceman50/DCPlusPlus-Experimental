/*
 * Copyright (C) 2026 iceman50
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "stdinc.h"
#include <dcpp/hub/ProtectedIps.h>

#include <dcpp/util/Util.h>

#include <algorithm>
#include <system_error>

namespace dcpp {

ProtectedIps::ProtectedIps(StringList hosts_, Resolver resolver_) :
	hosts(std::move(hosts_)),
	resolver(std::move(resolver_))
{
}

ProtectedIps::~ProtectedIps() {
	wait();
}

bool ProtectedIps::contains(const string& ip) const {
	if(ip.empty()) {
		return false;
	}

	std::lock_guard<std::mutex> l(mtx);
	return std::find(ips.begin(), ips.end(), ip) != ips.end();
}

bool ProtectedIps::refreshIfDue(uint64_t tick) {
	std::lock_guard<std::mutex> l(mtx);
	if(resolving) {
		return false;
	}

	const uint64_t interval = lastFound ? REFRESH_INTERVAL : RETRY_INTERVAL;
	if(requested && tick < lastRequest + interval) {
		return false;
	}

	requested = true;
	lastRequest = tick;
	lastFound = false;

	// The previous worker set resolving to false as its last locked step, so this only waits for it to return.
	if(worker.joinable()) {
		worker.join();
	}

	resolving = true;
	try {
		worker = std::thread(&ProtectedIps::resolve, this);
	} catch(const std::system_error&) {
		resolving = false;
		return false;
	}
	return true;
}

void ProtectedIps::wait() {
	std::thread finished;
	{
		std::lock_guard<std::mutex> l(mtx);
		finished = std::move(worker);
	}
	if(finished.joinable()) {
		finished.join();
	}
}

void ProtectedIps::resolve() {
	StringList found;
	try {
		for(const auto& host: hosts) {
			const auto ip = resolver(host);
			// A name that didn't resolve gives an empty address, and a private one is no hub list.
			if(ip.empty() || Util::isPrivateIp(ip, false)) {
				continue;
			}
			found.push_back(ip);
		}
	} catch(...) {
		// Keep what was found; the next lookup tries again.
	}

	std::lock_guard<std::mutex> l(mtx);
	if(!found.empty()) {
		// A lookup that found nothing (no network) leaves the addresses from the last good one.
		ips = std::move(found);
		lastFound = true;
	}
	resolving = false;
}

} // namespace dcpp
