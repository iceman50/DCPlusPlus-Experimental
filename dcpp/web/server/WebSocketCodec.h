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

#ifndef DCPLUSPLUS_DCPP_WEB_WEBSOCKET_CODEC_H
#define DCPLUSPLUS_DCPP_WEB_WEBSOCKET_CODEC_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace dcpp {
namespace web {
namespace ws {

using std::string;

enum Opcode : uint8_t {
	OP_CONTINUATION = 0x0,
	OP_TEXT = 0x1,
	OP_BINARY = 0x2,
	OP_CLOSE = 0x8,
	OP_PING = 0x9,
	OP_PONG = 0xA
};

namespace CloseCode {
	constexpr uint16_t Normal = 1000;
	constexpr uint16_t GoingAway = 1001;
	constexpr uint16_t ProtocolError = 1002;
	constexpr uint16_t Unsupported = 1003;
	constexpr uint16_t NoStatus = 1005;
	constexpr uint16_t InvalidData = 1007;
	constexpr uint16_t PolicyViolation = 1008;
	constexpr uint16_t TooBig = 1009;
	constexpr uint16_t InternalError = 1011;
}

/** The Sec-WebSocket-Accept value for a client's Sec-WebSocket-Key (RFC 6455, section 4.2.2). */
string acceptKey(const string& clientKey);

/** A client key is the base64 of 16 random bytes. */
bool isValidClientKey(const string& key);

/** A close code a peer may send: the registered ones and the application range, never 1004-1006 or 1015. */
bool isValidCloseCode(uint16_t code) noexcept;

/** One frame, as a server sends it (never masked). Control frames must have at most 125 bytes. */
string buildFrame(Opcode op, const string& payload, bool fin = true);

/** A close frame; the reason is cut to fit the 125-byte control frame limit. */
string buildClose(uint16_t code, const string& reason = string());

/**
 * What the reader hands back. Text and Binary are complete messages; fragments are joined. After an
 * Error the reader is finished: send a close frame with `code` and drop the connection.
 */
struct Event {
	enum class Type { Text, Binary, Ping, Pong, Close, Error };

	Type type = Type::Error;
	string data;
	/** For Close: the peer's code (NoStatus when it sent none). For Error: the code to close with. */
	uint16_t code = 0;
	/** For Close: the peer's reason. For Error: a short description for the log. */
	string reason;
};

/**
 * Incremental decoder for frames sent by a client. It enforces what RFC 6455 requires of a server:
 * masked frames only, no reserved bits (no extension is negotiated), minimal length encoding,
 * control frames short and unfragmented, correct fragment order, valid UTF-8 in text and close
 * reasons, and a cap on the size of a message so a peer can't make the server buffer without limit.
 */
class Reader {
public:
	explicit Reader(size_t maxMessageBytes = 16 * 1024 * 1024) : maxMessage(maxMessageBytes) { }

	/** Change the largest message accepted; applies to the frames not yet looked at. */
	void setMaxMessage(size_t bytes) noexcept { maxMessage = bytes; }

	/** Add received bytes. Call next() until it returns false before adding more. */
	void append(const char* data, size_t len);
	void append(const string& data) { append(data.data(), data.size()); }

	/** The next complete event, or false when more bytes are needed (or the reader has failed). */
	bool next(Event& event);

	bool failed() const noexcept { return errored; }

	/** Bytes held that don't make a complete frame yet. */
	size_t buffered() const noexcept { return buf.size() - pos; }

private:
	bool fail(Event& event, uint16_t code, const char* why);

	size_t maxMessage;
	string buf;
	size_t pos = 0;
	bool errored = false;

	// A fragmented data message in progress.
	bool inMessage = false;
	Opcode messageOp = OP_TEXT;
	string message;
};

}
}
}

#endif
