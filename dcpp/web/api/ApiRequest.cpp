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
#include <dcpp/web/api/ApiRequest.h>

#include <dcpp/web/server/HttpMessage.h>

#include <algorithm>
#include <cstdlib>
#include <limits>

namespace dcpp {
namespace web {

ApiRequest::ApiRequest(const std::string& url, const std::string& methodIn, json&& body, const SessionPtr& s, DeferF defer) :
	session(s), path(url), methodStr(methodIn), requestJson(std::move(body)), deferF(std::move(defer))
{
	if(url.compare(0, 4, "/api") != 0 || (url.size() > 4 && url[4] != '/')) {
		throw std::invalid_argument("Invalid URL path (the path should start with /api/v1/)");
	}

	// The pieces are decoded one at a time, so an encoded slash stays inside its piece.
	size_t pos = 4;
	while(pos < url.size()) {
		auto end = url.find('/', pos);
		if(end == std::string::npos) {
			end = url.size();
		}

		if(end > pos) {
			std::string piece;
			if(!percentDecode(url.substr(pos, end - pos), piece, false) || piece.find('\0') != std::string::npos) {
				throw std::invalid_argument("Invalid URL encoding");
			}
			pathTokens.push_back(std::move(piece));
		}
		pos = end + 1;
	}

	if(methodStr == "GET") {
		method = METHOD_GET;
	} else if(methodStr == "POST") {
		method = METHOD_POST;
	} else if(methodStr == "PUT") {
		method = METHOD_PUT;
	} else if(methodStr == "DELETE") {
		method = METHOD_DELETE;
	} else if(methodStr == "PATCH") {
		method = METHOD_PATCH;
	} else {
		throw std::invalid_argument("Unsupported method");
	}

	// The version and the module are always there.
	if(pathTokens.size() < 2) {
		throw std::invalid_argument("Not enough URL parameters");
	}

	const auto version = pathTokens.front();
	pathTokens.pop_front();
	apiModule = pathTokens.front();
	pathTokens.pop_front();

	if(version.size() < 2 || version[0] != 'v') {
		throw std::invalid_argument("Invalid API version format");
	}
	for(size_t i = 1; i < version.size(); ++i) {
		if(version[i] < '0' || version[i] > '9') {
			throw std::invalid_argument("Invalid API version format");
		}
	}
	apiVersion = version.size() > 6 ? -1 : std::atoi(version.c_str() + 1);
}

const std::string& ApiRequest::getPathTokenAt(size_t index) const {
	return pathTokens.at(index);
}

void ApiRequest::popParam(size_t count) noexcept {
	if(count > pathTokens.size()) {
		count = pathTokens.size();
	}
	pathTokens.erase(pathTokens.begin(), pathTokens.begin() + static_cast<std::ptrdiff_t>(count));
}

const std::string& ApiRequest::getStringParam(const std::string& name) const {
	return namedParameters.at(name);
}

size_t ApiRequest::getTokenParam(const std::string& name) const {
	// The matcher accepts digits only; a value too large for a size_t is clamped, and no entity has such an id.
	const auto& s = namedParameters.at(name);
	size_t v = 0;
	for(char c: s) {
		const size_t digit = static_cast<size_t>(c - '0');
		if(v > (SIZE_MAX - digit) / 10) {
			return SIZE_MAX;
		}
		v = v * 10 + digit;
	}
	return v;
}

int ApiRequest::getRangeParam(const std::string& name) const {
	// Up to 20 digits pass the parameter check: don't let a long one overflow.
	const auto value = std::strtoll(namedParameters.at(name).c_str(), nullptr, 10);
	return static_cast<int>(std::min<long long>(value, std::numeric_limits<int>::max()));
}

int64_t ApiRequest::getSizeParam(const std::string& name) const {
	return std::strtoll(namedParameters.at(name).c_str(), nullptr, 10);
}

ApiCompletionF ApiRequest::defer() const {
	if(!deferF) {
		throw RequestException(status::not_implemented, "This request can't be answered later");
	}
	return deferF();
}

}
}
