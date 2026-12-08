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
#include <dcpp/web/server/HttpParser.h>

#include <algorithm>

namespace dcpp {
namespace web {

namespace {

/** The default when no limit function is given: enough for any JSON request. */
constexpr size_t defaultBodyLimit = 1024 * 1024;

/** Longest Content-Length we read: 18 digits always fits in 64 bits. */
constexpr size_t maxLengthDigits = 18;

bool isTokenChar(unsigned char c) noexcept {
	if((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
		return true;
	}
	switch(c) {
	case '!': case '#': case '$': case '%': case '&': case '\'': case '*': case '+':
	case '-': case '.': case '^': case '_': case '`': case '|': case '~':
		return true;
	default:
		return false;
	}
}

bool isOws(char c) noexcept {
	return c == ' ' || c == '\t';
}

string trimOws(const string& s) {
	size_t b = 0, e = s.size();
	while(b < e && isOws(s[b])) ++b;
	while(e > b && isOws(s[e - 1])) --e;
	return s.substr(b, e - b);
}

bool allDigits(const string& s) noexcept {
	if(s.empty()) {
		return false;
	}
	for(char c: s) {
		if(c < '0' || c > '9') {
			return false;
		}
	}
	return true;
}

int hexDigit(char c) noexcept {
	if(c >= '0' && c <= '9') return c - '0';
	if(c >= 'a' && c <= 'f') return c - 'a' + 10;
	if(c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

}

HttpParser::HttpParser(const Limits& limits, BodyLimitF bodyLimit) : lim(limits), bodyLimitF(std::move(bodyLimit)) {
}

void HttpParser::fail(int status, const char* text) noexcept {
	st = State::Error;
	errStatus = status;
	errText = text;
	continuePending = false;
}

void HttpParser::reset() {
	st = State::Headers;
	req = HttpRequest();
	head.clear();
	errStatus = 0;
	errText.clear();
	bodyMode = BodyMode::None;
	contentLength = 0;
	bodyRead = 0;
	bodyLimit = 0;
	continuePending = false;
	chunkState = ChunkState::Size;
	chunkLine.clear();
	chunkLeft = 0;
	chunkOverhead = 0;
	dataEndSeen = 0;
}

bool HttpParser::takeContinueRequest() noexcept {
	if(st == State::Body && continuePending) {
		continuePending = false;
		return true;
	}
	return false;
}

size_t HttpParser::feed(const char* data, size_t len) {
	size_t used = 0;
	while(used < len && st != State::Complete && st != State::Error) {
		if(st == State::Headers) {
			used += consumeHead(data + used, len - used);
		} else if(bodyMode == BodyMode::Length) {
			used += consumeLengthBody(data + used, len - used);
		} else {
			used += consumeChunkedBody(data + used, len - used);
		}
	}
	return used;
}

size_t HttpParser::consumeHead(const char* data, size_t len) {
	size_t used = 0;
	while(used < len) {
		const char c = data[used++];
		if(c == '\0') {
			fail(400, "NUL in the request head");
			return used;
		}

		head.push_back(c);

		if(head.size() > lim.maxHeaderBytes) {
			fail(431, "The request headers are too large");
			return used;
		}

		const bool lineDone = c == '\n';
		if(!lineDone) {
			// Long before the request line ends is the case an oversized URL hits.
			if(head.size() > lim.maxRequestLine && head.find('\n') == string::npos) {
				fail(414, "The request line is too long");
				return used;
			}
			continue;
		}

		if(head.size() < 2 || head[head.size() - 2] != '\r') {
			fail(400, "A line ends without a carriage return");
			return used;
		}

		// A client may put an empty line before the request line (some send an extra CRLF after a
		// body); a couple are harmless, a stream of them is not.
		if(head == "\r\n") {
			if(++chunkOverhead > 2) {
				fail(400, "Too many empty lines before the request");
				return used;
			}
			head.clear();
			continue;
		}

		if(head.size() >= 4 && head.compare(head.size() - 4, 4, "\r\n\r\n") == 0) {
			chunkOverhead = 0;
			if(!parseHead()) {
				return used;
			}
			// The head is complete: parseHead left the parser in Complete, Body or Error.
			return used;
		}
	}
	return used;
}

bool HttpParser::parseHead() {
	// Every CR must be followed by LF and every LF preceded by CR, so splitting on CRLF is exact.
	for(size_t i = 0; i < head.size(); ++i) {
		if(head[i] == '\r' && (i + 1 >= head.size() || head[i + 1] != '\n')) {
			fail(400, "A carriage return without a line feed");
			return false;
		}
	}

	size_t pos = 0;
	bool first = true;
	size_t headerCount = 0;
	while(pos < head.size()) {
		const auto end = head.find("\r\n", pos);
		if(end == string::npos) {
			break;
		}
		const string line = head.substr(pos, end - pos);
		pos = end + 2;

		if(first) {
			first = false;
			if(!parseRequestLine(line)) {
				return false;
			}
			continue;
		}

		if(line.empty()) {
			break;
		}

		if(++headerCount > lim.maxHeaderCount) {
			fail(431, "Too many request headers");
			return false;
		}

		if(!parseHeaderLine(line)) {
			return false;
		}
	}

	return finishHeaders();
}

bool HttpParser::parseRequestLine(const string& line) {
	// METHOD SP target SP HTTP/x.y, single spaces, nothing else.
	const auto sp1 = line.find(' ');
	const auto sp2 = line.rfind(' ');
	if(sp1 == string::npos || sp2 == sp1) {
		fail(400, "Malformed request line");
		return false;
	}

	const string method = line.substr(0, sp1);
	const string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
	const string version = line.substr(sp2 + 1);

	if(method.empty() || method.size() > 16 ||
		!std::all_of(method.begin(), method.end(), [](char c) { return c >= 'A' && c <= 'Z'; }))
	{
		fail(400, "Invalid request method");
		return false;
	}

	if(version == "HTTP/1.1") {
		req.versionMinor = 1;
	} else if(version == "HTTP/1.0") {
		req.versionMinor = 0;
	} else if(version.compare(0, 5, "HTTP/") == 0) {
		fail(505, "Unsupported HTTP version");
		return false;
	} else {
		fail(400, "Malformed request line");
		return false;
	}

	if(target.empty() || (target[0] != '/' && target != "*")) {
		fail(400, "The request target must be a path");
		return false;
	}
	for(unsigned char c: target) {
		if(c <= 0x20 || c == 0x7f || c == '#') {
			fail(400, "Invalid character in the request target");
			return false;
		}
	}

	req.method = method;
	req.target = target;
	const auto q = target.find('?');
	if(q == string::npos) {
		req.path = target;
	} else {
		req.path = target.substr(0, q);
		req.query = target.substr(q + 1);
	}
	return true;
}

bool HttpParser::parseHeaderLine(const string& line) {
	if(isOws(line[0])) {
		fail(400, "Folded headers are not accepted");
		return false;
	}

	const auto colon = line.find(':');
	if(colon == string::npos || colon == 0) {
		fail(400, "Malformed header");
		return false;
	}

	const string name = line.substr(0, colon);
	for(unsigned char c: name) {
		if(!isTokenChar(c)) {
			// This includes a space before the colon, which servers disagree about.
			fail(400, "Invalid header name");
			return false;
		}
	}

	const string value = trimOws(line.substr(colon + 1));
	for(unsigned char c: value) {
		if((c < 0x20 && c != '\t') || c == 0x7f) {
			fail(400, "Invalid character in a header value");
			return false;
		}
	}

	req.headers.emplace_back(name, value);
	return true;
}

bool HttpParser::finishHeaders() {
	if(req.method.empty()) {
		fail(400, "Missing request line");
		return false;
	}

	// Message framing: exactly one way of telling where the body ends.
	bool haveLength = false;
	string lengthText;
	bool haveCoding = false;
	string codingText;
	for(const auto& h: req.headers) {
		if(iequals(h.first, "Content-Length")) {
			if(haveLength && h.second != lengthText) {
				fail(400, "Conflicting Content-Length headers");
				return false;
			}
			haveLength = true;
			lengthText = h.second;
		} else if(iequals(h.first, "Transfer-Encoding")) {
			if(haveCoding) {
				fail(400, "More than one Transfer-Encoding header");
				return false;
			}
			haveCoding = true;
			codingText = h.second;
		}
	}

	if(haveLength && haveCoding) {
		fail(400, "Content-Length together with Transfer-Encoding");
		return false;
	}

	if(haveCoding) {
		if(req.versionMinor < 1) {
			fail(400, "Transfer-Encoding needs HTTP/1.1");
			return false;
		}
		if(!iequals(codingText, "chunked")) {
			fail(501, "Only the chunked transfer coding is supported");
			return false;
		}
		bodyMode = BodyMode::Chunked;
	} else if(haveLength) {
		if(!allDigits(lengthText) || lengthText.size() > maxLengthDigits) {
			fail(400, "Invalid Content-Length");
			return false;
		}
		contentLength = std::stoull(lengthText);
		bodyMode = contentLength == 0 ? BodyMode::None : BodyMode::Length;
	}

	// Connection handling.
	if(req.versionMinor >= 1) {
		req.keepAlive = !req.headerHasToken("Connection", "close");
	} else {
		req.keepAlive = req.headerHasToken("Connection", "keep-alive");
	}

	bodyLimit = bodyLimitF ? bodyLimitF(req) : defaultBodyLimit;
	if(bodyMode == BodyMode::Length && contentLength > bodyLimit) {
		// Don't read it, and don't keep the connection: the body is still on its way.
		req.keepAlive = false;
		fail(413, "The request body is too large");
		return false;
	}

	if(const auto expect = req.findHeader("Expect")) {
		if(!iequals(*expect, "100-continue")) {
			fail(400, "Unsupported Expect header");
			return false;
		}
		if(req.versionMinor >= 1 && bodyMode != BodyMode::None) {
			req.expectContinue = true;
			continuePending = true;
		}
	}

	if(bodyMode == BodyMode::None) {
		st = State::Complete;
	} else {
		if(bodyMode == BodyMode::Length) {
			req.body.reserve(static_cast<size_t>(std::min<uint64_t>(contentLength, 1024 * 1024)));
		}
		st = State::Body;
	}
	return true;
}

size_t HttpParser::consumeLengthBody(const char* data, size_t len) {
	const uint64_t left = contentLength - bodyRead;
	const size_t take = static_cast<size_t>(std::min<uint64_t>(left, len));
	req.body.append(data, take);
	bodyRead += take;
	if(bodyRead == contentLength) {
		st = State::Complete;
	}
	return take;
}

bool HttpParser::checkChunkSizeLine() {
	// "<hex>[;extension]" ; the extension is ignored but must not contain control characters.
	string hex = chunkLine;
	const auto semi = hex.find(';');
	if(semi != string::npos) {
		for(unsigned char c: hex.substr(semi)) {
			if((c < 0x20 && c != '\t') || c == 0x7f) {
				fail(400, "Invalid chunk extension");
				return false;
			}
		}
		hex.resize(semi);
	}
	hex = trimOws(hex);

	if(hex.empty() || hex.size() > 16) {
		fail(400, "Invalid chunk size");
		return false;
	}

	uint64_t size = 0;
	for(char c: hex) {
		const int d = hexDigit(c);
		if(d < 0) {
			fail(400, "Invalid chunk size");
			return false;
		}
		size = (size << 4) | static_cast<uint64_t>(d);
	}

	if(size == 0) {
		chunkState = ChunkState::Trailer;
		chunkLine.clear();
		return true;
	}

	if(size > bodyLimit || bodyRead > bodyLimit - size) {
		req.keepAlive = false;
		fail(413, "The request body is too large");
		return false;
	}

	chunkLeft = size;
	chunkState = ChunkState::Data;
	return true;
}

size_t HttpParser::consumeChunkedBody(const char* data, size_t len) {
	size_t used = 0;
	while(used < len && st == State::Body) {
		switch(chunkState) {
		case ChunkState::Size:
		case ChunkState::Trailer: {
			const char c = data[used++];
			if(++chunkOverhead > lim.maxChunkOverhead + bodyRead / 64) {
				fail(400, "Too much chunk framing");
				return used;
			}
			if(c == '\0') {
				fail(400, "NUL in chunk framing");
				return used;
			}
			if(c != '\n') {
				chunkLine.push_back(c);
				break;
			}
			if(chunkLine.empty() || chunkLine.back() != '\r') {
				fail(400, "A chunk line ends without a carriage return");
				return used;
			}
			chunkLine.pop_back();
			if(chunkLine.find('\r') != string::npos) {
				fail(400, "A carriage return inside a chunk line");
				return used;
			}

			if(chunkState == ChunkState::Size) {
				if(!checkChunkSizeLine()) {
					return used;
				}
				chunkLine.clear();
			} else {
				// Trailer lines are read and thrown away; an empty line ends the request.
				const bool end = chunkLine.empty();
				chunkLine.clear();
				if(end) {
					st = State::Complete;
					return used;
				}
			}
			break;
		}
		case ChunkState::Data: {
			const size_t take = static_cast<size_t>(std::min<uint64_t>(chunkLeft, len - used));
			req.body.append(data + used, take);
			used += take;
			bodyRead += take;
			chunkLeft -= take;
			if(chunkLeft == 0) {
				chunkState = ChunkState::DataEnd;
				dataEndSeen = 0;
			}
			break;
		}
		case ChunkState::DataEnd: {
			const char c = data[used++];
			if(++chunkOverhead > lim.maxChunkOverhead + bodyRead / 64) {
				fail(400, "Too much chunk framing");
				return used;
			}
			if(c != (dataEndSeen == 0 ? '\r' : '\n')) {
				fail(400, "A chunk is not followed by a line break");
				return used;
			}
			if(++dataEndSeen == 2) {
				chunkState = ChunkState::Size;
				chunkLine.clear();
			}
			break;
		}
		}
	}
	return used;
}

}
}
