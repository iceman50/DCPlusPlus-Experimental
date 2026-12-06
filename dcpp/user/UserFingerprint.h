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

#ifndef DCPLUSPLUS_DCPP_USER_FINGERPRINT_H
#define DCPLUSPLUS_DCPP_USER_FINGERPRINT_H

#include <cstdint>
#include <string>

namespace dcpp {

/**
 * What a hub tells us about an online user that is enough to notice one person who appears under
 * several identities: NMDC derives the CID from nick and hub, so the same person on two hubs, or a
 * clone with a different nick suffix, is a different User for every one of them. Only the answers
 * "same address and a related nick" or "same address and the same share size" count as one person.
 *
 * The rule follows the clone detection RoLex added to FearDC++: https://github.com/RoLex/feardc/issues/5
 */
struct UserFingerprint {
	/** False when the user is offline, so that nothing at all is known about them. */
	bool known = false;
	std::string ip4;
	std::string ip6;
	/** Lower-cased. */
	std::string nick;
	int64_t share = 0;

	/** Whether the hub gave us an address to compare; nobody is a clone without one. */
	bool hasAddress() const { return known && (!ip4.empty() || !ip6.empty()); }

	/**
	 * Equal nicks, or one nick (at least three characters) inside the other, as in "[fly]Cool_ABC"
	 * and "[fly]Cool_ABC_R123". Both nicks must already be lower-cased.
	 */
	static bool nicksRelated(const std::string& a, const std::string& b) {
		if(a.empty() || b.empty()) {
			return false;
		}
		if(a == b) {
			return true;
		}
		const auto& shorter = a.size() < b.size() ? a : b;
		const auto& longer = a.size() < b.size() ? b : a;
		return shorter.size() >= 3 && longer.find(shorter) != std::string::npos;
	}

	/** Same address, and then either a related nick or exactly the same, non-zero share size. */
	bool isClone(const UserFingerprint& other) const {
		if(!hasAddress() || !other.hasAddress()) {
			return false;
		}
		const bool sameAddress = (!ip4.empty() && ip4 == other.ip4) || (!ip6.empty() && ip6 == other.ip6);
		if(!sameAddress) {
			return false;
		}
		return (share > 0 && share == other.share) || nicksRelated(nick, other.nick);
	}
};

}

#endif
