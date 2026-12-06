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

#ifndef DCPLUSPLUS_DCPP_WEB_HTTP_PARSER_H
#define DCPLUSPLUS_DCPP_WEB_HTTP_PARSER_H

#include <dcpp/web/server/HttpMessage.h>

#include <cstdint>
#include <functional>

namespace dcpp {
namespace web {

/**
 * An incremental HTTP/1.x request parser for a server that faces a hostile network. It never
 * allocates more than its limits allow, whatever the peer sends, and it refuses anything that
 * different servers could read differently (bare line feeds, folded headers, two lengths, a length
 * together with a transfer coding, whitespace before a header colon).
 *
 * Feed bytes as they arrive. When feed() returns, check state(): Complete means request() is
 * ready and any bytes feed() did not consume belong to the next request (call reset() and feed
 * them again); Error means answer with errorStatus() and close the connection.
 */
class HttpParser {
public:
	struct Limits {
		/** The request line, in bytes. */
		size_t maxRequestLine = 8192;
		/** The request line and all headers, in bytes. */
		size_t maxHeaderBytes = 32 * 1024;
		size_t maxHeaderCount = 100;
		/** Chunk framing (sizes, extensions, trailers), in bytes, per request. */
		size_t maxChunkOverhead = 16 * 1024;
	};

	/** How large a body the request may have; called once, when the headers are complete. */
	typedef std::function<size_t (const HttpRequest&)> BodyLimitF;

	enum class State {
		/** Reading the request line and headers. */
		Headers,
		/** The headers are complete and the body is being read. */
		Body,
		Complete,
		Error
	};

	HttpParser(const Limits& limits, BodyLimitF bodyLimit);
	explicit HttpParser(BodyLimitF bodyLimit = nullptr) : HttpParser(Limits(), std::move(bodyLimit)) { }

	/** Parse from the data; returns how many bytes were used. Stops at the end of a request or an error. */
	size_t feed(const char* data, size_t len);
	size_t feed(const string& data) { return feed(data.data(), data.size()); }

	State state() const noexcept { return st; }
	bool complete() const noexcept { return st == State::Complete; }
	bool failed() const noexcept { return st == State::Error; }

	/** True once, when the headers are complete and the peer waits for "100 Continue" to send the body. */
	bool takeContinueRequest() noexcept;

	const HttpRequest& request() const noexcept { return req; }
	HttpRequest& request() noexcept { return req; }

	/** The status to answer with after an error: 400, 411, 413, 414, 431, 501 or 505. */
	int errorStatus() const noexcept { return errStatus; }
	const string& errorText() const noexcept { return errText; }

	/** Forget the finished request and get ready for the next one. */
	void reset();

private:
	enum class BodyMode { None, Length, Chunked };
	enum class ChunkState { Size, Data, DataEnd, Trailer };

	void fail(int status, const char* text) noexcept;
	size_t consumeHead(const char* data, size_t len);
	bool parseHead();
	bool parseRequestLine(const string& line);
	bool parseHeaderLine(const string& line);
	bool finishHeaders();
	size_t consumeLengthBody(const char* data, size_t len);
	size_t consumeChunkedBody(const char* data, size_t len);
	bool checkChunkSizeLine();

	Limits lim;
	BodyLimitF bodyLimitF;

	State st = State::Headers;
	HttpRequest req;
	string head;
	int errStatus = 0;
	string errText;

	BodyMode bodyMode = BodyMode::None;
	uint64_t contentLength = 0;
	uint64_t bodyRead = 0;
	size_t bodyLimit = 0;
	bool continuePending = false;

	ChunkState chunkState = ChunkState::Size;
	string chunkLine;
	uint64_t chunkLeft = 0;
	size_t chunkOverhead = 0;
	size_t dataEndSeen = 0;
};

}
}

#endif
