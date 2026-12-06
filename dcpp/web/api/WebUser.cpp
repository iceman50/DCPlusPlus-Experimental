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
#include <dcpp/web/api/WebUser.h>

#include <dcpp/core/crypto/PasswordHash.h>

namespace dcpp {
namespace web {

namespace {

uint32_t bit(Access a) noexcept {
	return uint32_t(1) << static_cast<int>(a);
}

}

WebUser::WebUser(const std::string& name, bool admin) : userName(name) {
	if(admin) {
		permissions = bit(Access::ADMIN);
	}
}

bool WebUser::hasPermission(Access access) const noexcept {
	if(access == Access::ANY) {
		return true;
	}
	if(access == Access::NONE || static_cast<int>(access) < 0 || access >= Access::LAST) {
		return false;
	}

	const auto p = permissions.load();
	return (p & bit(access)) != 0 || (p & bit(Access::ADMIN)) != 0;
}

bool WebUser::isAdmin() const noexcept {
	return (permissions.load() & bit(Access::ADMIN)) != 0;
}

void WebUser::setPermissions(const std::vector<std::string>& names) noexcept {
	uint32_t p = 0;
	for(const auto& n: names) {
		const auto a = stringToAccess(n);
		if(a != Access::LAST) {
			p |= bit(a);
		}
	}
	permissions = p;
}

AccessList WebUser::getPermissions() const noexcept {
	AccessList ret;
	const auto p = permissions.load();
	for(int i = static_cast<int>(Access::ADMIN); i < static_cast<int>(Access::LAST); ++i) {
		if(p & bit(static_cast<Access>(i))) {
			ret.push_back(static_cast<Access>(i));
		}
	}
	return ret;
}

int WebUser::countPermissions() const noexcept {
	return static_cast<int>(getPermissions().size());
}

std::vector<std::string> WebUser::permissionsToStringList(const AccessList& permissions) {
	std::vector<std::string> ret;
	for(auto a: permissions) {
		ret.push_back(accessToString(a));
	}
	return ret;
}

void WebUser::setPassword(const std::string& plain) {
	auto hash = PasswordHash::create(plain);
	std::lock_guard<std::mutex> l(mutex);
	passwordHash = std::move(hash);
}

bool WebUser::setPasswordHash(const std::string& stored) noexcept {
	if(!PasswordHash::isValid(stored)) {
		return false;
	}
	std::lock_guard<std::mutex> l(mutex);
	passwordHash = stored;
	return true;
}

std::string WebUser::getPasswordHash() const {
	std::lock_guard<std::mutex> l(mutex);
	return passwordHash;
}

bool WebUser::matchPassword(const std::string& plain) const noexcept {
	auto hash = getPasswordHash();
	return !hash.empty() && PasswordHash::verify(plain, hash);
}

bool WebUser::validateUsername(const std::string& name) noexcept {
	if(name.empty() || name.size() > maxNameLength) {
		return false;
	}
	for(unsigned char c: name) {
		if(!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')) {
			return false;
		}
	}
	return true;
}

}
}
