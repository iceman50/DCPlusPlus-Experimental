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
#include <dcpp/web/server/WebEncoding.h>

#include <dcpp/core/crypto/SecureRandom.h>

#include <openssl/evp.h>

#include <stdexcept>

namespace dcpp {
namespace web {

namespace {

const char base64Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int base64Value(char c) noexcept {
	if(c >= 'A' && c <= 'Z') return c - 'A';
	if(c >= 'a' && c <= 'z') return c - 'a' + 26;
	if(c >= '0' && c <= '9') return c - '0' + 52;
	if(c == '+') return 62;
	if(c == '/') return 63;
	return -1;
}

}

string base64Encode(const string& data) {
	string out;
	out.reserve((data.size() + 2) / 3 * 4);
	size_t i = 0;
	while(i + 3 <= data.size()) {
		const uint32_t v = (static_cast<uint8_t>(data[i]) << 16) | (static_cast<uint8_t>(data[i + 1]) << 8) |
			static_cast<uint8_t>(data[i + 2]);
		out += base64Alphabet[(v >> 18) & 63];
		out += base64Alphabet[(v >> 12) & 63];
		out += base64Alphabet[(v >> 6) & 63];
		out += base64Alphabet[v & 63];
		i += 3;
	}
	const size_t rest = data.size() - i;
	if(rest == 1) {
		const uint32_t v = static_cast<uint8_t>(data[i]) << 16;
		out += base64Alphabet[(v >> 18) & 63];
		out += base64Alphabet[(v >> 12) & 63];
		out += "==";
	} else if(rest == 2) {
		const uint32_t v = (static_cast<uint8_t>(data[i]) << 16) | (static_cast<uint8_t>(data[i + 1]) << 8);
		out += base64Alphabet[(v >> 18) & 63];
		out += base64Alphabet[(v >> 12) & 63];
		out += base64Alphabet[(v >> 6) & 63];
		out += '=';
	}
	return out;
}

bool base64Decode(const string& text, string& out) {
	out.clear();
	if(text.size() % 4 != 0) {
		return false;
	}
	out.reserve(text.size() / 4 * 3);
	for(size_t i = 0; i < text.size(); i += 4) {
		const bool last = i + 4 == text.size();
		int pad = 0;
		if(last) {
			if(text[i + 3] == '=') {
				pad = text[i + 2] == '=' ? 2 : 1;
			}
		}
		int v[4] = { 0, 0, 0, 0 };
		for(int j = 0; j < 4 - pad; ++j) {
			v[j] = base64Value(text[i + j]);
			if(v[j] < 0) {
				return false;
			}
		}
		// A '=' anywhere but the final one or two positions was caught above (it is not in the alphabet).
		const uint32_t n = (static_cast<uint32_t>(v[0]) << 18) | (static_cast<uint32_t>(v[1]) << 12) |
			(static_cast<uint32_t>(v[2]) << 6) | static_cast<uint32_t>(v[3]);
		out += static_cast<char>((n >> 16) & 0xff);
		if(pad < 2) {
			out += static_cast<char>((n >> 8) & 0xff);
		}
		if(pad < 1) {
			out += static_cast<char>(n & 0xff);
		}
		// The unused low bits must be zero, so each value has one spelling.
		if(pad == 2 && (v[1] & 0x0f) != 0) {
			return false;
		}
		if(pad == 1 && (v[2] & 0x03) != 0) {
			return false;
		}
	}
	return true;
}

string sha1(const string& data) {
	unsigned char md[EVP_MAX_MD_SIZE];
	unsigned int mdLen = 0;
	if(EVP_Digest(data.data(), data.size(), md, &mdLen, EVP_sha1(), nullptr) != 1) {
		return string();
	}
	return string(reinterpret_cast<const char*>(md), mdLen);
}

bool isValidUtf8(const char* data, size_t len) noexcept {
	const auto* s = reinterpret_cast<const unsigned char*>(data);
	size_t i = 0;
	while(i < len) {
		const unsigned char c = s[i];
		if(c < 0x80) {
			++i;
			continue;
		}
		size_t need;
		uint32_t cp;
		uint32_t min;
		if((c & 0xE0) == 0xC0) {
			need = 1; cp = c & 0x1F; min = 0x80;
		} else if((c & 0xF0) == 0xE0) {
			need = 2; cp = c & 0x0F; min = 0x800;
		} else if((c & 0xF8) == 0xF0) {
			need = 3; cp = c & 0x07; min = 0x10000;
		} else {
			return false;
		}
		// The continuation bytes must all be present: len - i - 1 bytes follow this one.
		if(need > len - i - 1) {
			return false;
		}
		for(size_t k = 1; k <= need; ++k) {
			if((s[i + k] & 0xC0) != 0x80) {
				return false;
			}
			cp = (cp << 6) | (s[i + k] & 0x3F);
		}
		if(cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
			return false;
		}
		i += need + 1;
	}
	return true;
}

string truncateUtf8(const string& s, size_t maxBytes) {
	if(s.size() <= maxBytes) {
		return s;
	}
	size_t cut = maxBytes;
	// Step back over continuation bytes to the start of the sequence that would be split.
	while(cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) {
		--cut;
	}
	return s.substr(0, cut);
}

string sha256Hex(const string& data) {
	unsigned char md[EVP_MAX_MD_SIZE];
	unsigned int len = 0;
	if(EVP_Digest(data.data(), data.size(), md, &len, EVP_sha256(), nullptr) != 1) {
		throw std::runtime_error("SHA-256 failed");
	}

	static const char hex[] = "0123456789abcdef";
	string out;
	out.reserve(len * 2);
	for(unsigned int i = 0; i < len; ++i) {
		out += hex[md[i] >> 4];
		out += hex[md[i] & 0x0F];
	}
	return out;
}

string randomUuid() {
	uint8_t b[16];
	SecureRandom::fill(b, sizeof(b));
	b[6] = static_cast<uint8_t>((b[6] & 0x0F) | 0x40);
	b[8] = static_cast<uint8_t>((b[8] & 0x3F) | 0x80);
	static const char hex[] = "0123456789abcdef";
	string out;
	out.reserve(36);
	for(int i = 0; i < 16; ++i) {
		if(i == 4 || i == 6 || i == 8 || i == 10) {
			out += '-';
		}
		out += hex[b[i] >> 4];
		out += hex[b[i] & 0x0F];
	}
	return out;
}

bool secureEquals(const string& a, const string& b) noexcept {
	const size_t n = a.size() > b.size() ? a.size() : b.size();
	unsigned char diff = a.size() == b.size() ? 0 : 1;
	for(size_t i = 0; i < n; ++i) {
		const unsigned char x = i < a.size() ? static_cast<unsigned char>(a[i]) : 0;
		const unsigned char y = i < b.size() ? static_cast<unsigned char>(b[i]) : 0;
		diff |= static_cast<unsigned char>(x ^ y);
	}
	return diff == 0;
}

}
}
