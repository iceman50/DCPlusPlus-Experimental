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

#ifndef DCPLUSPLUS_DCPP_WEB_HTTP_MESSAGE_H
#define DCPLUSPLUS_DCPP_WEB_HTTP_MESSAGE_H

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace dcpp {
namespace web {

using std::string;

typedef std::vector<std::pair<string, string>> HeaderList;

/** ASCII case-insensitive equality, as header names and tokens need. */
bool iequals(const string& a, const string& b) noexcept;

/** A request as the parser hands it over. Everything here came from the peer and is untrusted. */
struct HttpRequest {
	string method;
	/** The request target exactly as sent, always starting with '/' (or "*"). */
	string target;
	/** The target before the first '?', not percent-decoded. */
	string path;
	/** The target after the first '?', not percent-decoded; empty when there is none. */
	string query;
	int versionMinor = 1;
	HeaderList headers;
	string body;
	/** Whether the connection may carry another request after this one. */
	bool keepAlive = true;
	/** The peer waits for "100 Continue" before sending the body. */
	bool expectContinue = false;

	/** The first header with this name (case-insensitive), or nullptr. */
	const string* findHeader(const string& name) const noexcept;
	/** The first header with this name, or an empty string. */
	const string& header(const string& name) const noexcept;
	/** Whether a comma-separated header (such as Connection) lists this token. */
	bool headerHasToken(const string& name, const string& token) const noexcept;
};

struct HttpResponse {
	int status = 200;
	HeaderList headers;
	string body;
	/** Ask the peer to close the connection after this response. */
	bool close = false;
	/** No body is written (HEAD), but Content-Length still describes the body. */
	bool headOnly = false;

	void addHeader(const string& name, const string& value);
	/** The reason phrase for a status code. */
	static const char* reason(int status) noexcept;

	/** Status line, headers (with Content-Length) and the body unless headOnly. */
	string serialize() const;
};

/**
 * Decode %XX sequences, and optionally '+' as a space. Fails on a truncated or non-hex escape.
 * The result can contain any byte, including NUL; callers that use it as a path must check it.
 */
bool percentDecode(const string& in, string& out, bool plusIsSpace = false);

/** A path that is safe to join onto a directory: no NUL, no backslash, no "." or ".." segment. */
bool isSafeRelativePath(const string& decoded) noexcept;

}
}

#endif
