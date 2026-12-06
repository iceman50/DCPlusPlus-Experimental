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

#ifndef DCPLUSPLUS_DCPP_WEB_ENCODING_H
#define DCPLUSPLUS_DCPP_WEB_ENCODING_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace dcpp {
namespace web {

using std::string;

/** Standard base64 with padding (RFC 4648). */
string base64Encode(const string& data);

/** Strict decoder: standard alphabet, correct padding, no whitespace. Returns false for anything else. */
bool base64Decode(const string& text, string& out);

/** SHA-1 digest, as the WebSocket handshake needs it (20 raw bytes). */
string sha1(const string& data);

/** SHA-256 of the data as 64 lower-case hex digits. */
string sha256Hex(const string& data);

/** Whether the bytes are well-formed UTF-8: no overlong forms, no surrogates, nothing above U+10FFFF. */
bool isValidUtf8(const char* data, size_t len) noexcept;
inline bool isValidUtf8(const string& s) noexcept { return isValidUtf8(s.data(), s.size()); }

/** Cut a string to at most maxBytes without splitting a UTF-8 sequence. */
string truncateUtf8(const string& s, size_t maxBytes);

/** A random identifier in the 8-4-4-4-12 form, with the version and variant bits of a version 4 UUID. */
string randomUuid();

/** Constant-time equality for secrets; the time depends only on the length of the longer input. */
bool secureEquals(const string& a, const string& b) noexcept;

}
}

#endif
