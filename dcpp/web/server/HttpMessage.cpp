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
#include <dcpp/web/server/HttpMessage.h>

namespace dcpp {
namespace web {

namespace {

char lower(char c) noexcept {
	return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

int hexValue(char c) noexcept {
	if(c >= '0' && c <= '9') return c - '0';
	if(c >= 'a' && c <= 'f') return c - 'a' + 10;
	if(c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

const string emptyString;

}

bool iequals(const string& a, const string& b) noexcept {
	if(a.size() != b.size()) {
		return false;
	}
	for(size_t i = 0; i < a.size(); ++i) {
		if(lower(a[i]) != lower(b[i])) {
			return false;
		}
	}
	return true;
}

const string* HttpRequest::findHeader(const string& name) const noexcept {
	for(const auto& h: headers) {
		if(iequals(h.first, name)) {
			return &h.second;
		}
	}
	return nullptr;
}

const string& HttpRequest::header(const string& name) const noexcept {
	auto h = findHeader(name);
	return h ? *h : emptyString;
}

bool HttpRequest::headerHasToken(const string& name, const string& token) const noexcept {
	for(const auto& h: headers) {
		if(!iequals(h.first, name)) {
			continue;
		}
		const auto& v = h.second;
		size_t pos = 0;
		while(pos <= v.size()) {
			auto end = v.find(',', pos);
			if(end == string::npos) {
				end = v.size();
			}
			auto b = pos, e = end;
			while(b < e && (v[b] == ' ' || v[b] == '\t')) ++b;
			while(e > b && (v[e - 1] == ' ' || v[e - 1] == '\t')) --e;
			if(iequals(v.substr(b, e - b), token)) {
				return true;
			}
			pos = end + 1;
		}
	}
	return false;
}

void HttpResponse::addHeader(const string& name, const string& value) {
	headers.emplace_back(name, value);
}

const char* HttpResponse::reason(int status) noexcept {
	switch(status) {
	case 100: return "Continue";
	case 101: return "Switching Protocols";
	case 200: return "OK";
	case 201: return "Created";
	case 204: return "No Content";
	case 206: return "Partial Content";
	case 303: return "See Other";
	case 304: return "Not Modified";
	case 400: return "Bad Request";
	case 401: return "Unauthorized";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 405: return "Method Not Allowed";
	case 406: return "Not Acceptable";
	case 408: return "Request Timeout";
	case 409: return "Conflict";
	case 411: return "Length Required";
	case 412: return "Precondition Failed";
	case 413: return "Payload Too Large";
	case 414: return "URI Too Long";
	case 416: return "Range Not Satisfiable";
	case 422: return "Unprocessable Entity";
	case 428: return "Precondition Required";
	case 429: return "Too Many Requests";
	case 431: return "Request Header Fields Too Large";
	case 500: return "Internal Server Error";
	case 501: return "Not Implemented";
	case 503: return "Service Unavailable";
	case 504: return "Gateway Timeout";
	case 505: return "HTTP Version Not Supported";
	default: return "Unknown";
	}
}

string HttpResponse::serialize() const {
	string out;
	out.reserve(256 + body.size());
	out += "HTTP/1.1 ";
	out += std::to_string(status);
	out += ' ';
	out += reason(status);
	out += "\r\n";

	for(const auto& h: headers) {
		// The framing headers are ours alone; a caller can't change them by accident.
		if(iequals(h.first, "Content-Length") || iequals(h.first, "Connection") ||
			iequals(h.first, "Transfer-Encoding"))
		{
			continue;
		}
		out += h.first;
		out += ": ";
		out += h.second;
		out += "\r\n";
	}

	// 1xx, 204 and 304 have no body and must not carry a length.
	const bool noBody = status < 200 || status == 204 || status == 304;
	if(!noBody) {
		out += "Content-Length: ";
		out += std::to_string(body.size());
		out += "\r\n";
	}
	if(close) {
		out += "Connection: close\r\n";
	}
	out += "\r\n";

	if(!noBody && !headOnly) {
		out += body;
	}
	return out;
}

bool percentDecode(const string& in, string& out, bool plusIsSpace) {
	out.clear();
	out.reserve(in.size());
	for(size_t i = 0; i < in.size(); ++i) {
		const char c = in[i];
		if(c == '%') {
			// Both hex digits must exist: the last valid index is size() - 1.
			if(in.size() < 3 || i > in.size() - 3) {
				return false;
			}
			const int hi = hexValue(in[i + 1]);
			const int lo = hexValue(in[i + 2]);
			if(hi < 0 || lo < 0) {
				return false;
			}
			out += static_cast<char>((hi << 4) | lo);
			i += 2;
		} else if(c == '+' && plusIsSpace) {
			out += ' ';
		} else {
			out += c;
		}
	}
	return true;
}

bool isSafeRelativePath(const string& decoded) noexcept {
	if(decoded.empty()) {
		return false;
	}
	size_t start = 0;
	while(start <= decoded.size()) {
		auto end = decoded.find('/', start);
		if(end == string::npos) {
			end = decoded.size();
		}
		const auto segment = decoded.substr(start, end - start);
		if(segment == "." || segment == "..") {
			return false;
		}
		start = end + 1;
	}
	for(unsigned char c: decoded) {
		if(c == 0 || c == '\\' || c < 0x20 || c == 0x7f) {
			return false;
		}
	}
	// A drive letter or stream name would escape the directory on Windows.
	return decoded.find(':') == string::npos;
}

}
}
