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
#include <dcpp/web/server/WebSocketCodec.h>

#include <dcpp/web/server/WebEncoding.h>

namespace dcpp {
namespace web {
namespace ws {

namespace {

const char handshakeGuid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

constexpr size_t maxControlPayload = 125;

}

string acceptKey(const string& clientKey) {
	return base64Encode(sha1(clientKey + handshakeGuid));
}

bool isValidClientKey(const string& key) {
	string raw;
	return key.size() == 24 && base64Decode(key, raw) && raw.size() == 16;
}

bool isValidCloseCode(uint16_t code) noexcept {
	if(code >= 3000 && code <= 4999) {
		return true;
	}
	switch(code) {
	case 1000: case 1001: case 1002: case 1003:
	case 1007: case 1008: case 1009: case 1010: case 1011:
	case 1012: case 1013: case 1014:
		return true;
	default:
		return false;
	}
}

string buildFrame(Opcode op, const string& payload, bool fin) {
	string out;
	out.reserve(payload.size() + 10);
	out += static_cast<char>((fin ? 0x80 : 0x00) | op);
	const size_t n = payload.size();
	if(n <= 125) {
		out += static_cast<char>(n);
	} else if(n <= 0xFFFF) {
		out += static_cast<char>(126);
		out += static_cast<char>((n >> 8) & 0xFF);
		out += static_cast<char>(n & 0xFF);
	} else {
		out += static_cast<char>(127);
		const uint64_t v = n;
		for(int shift = 56; shift >= 0; shift -= 8) {
			out += static_cast<char>((v >> shift) & 0xFF);
		}
	}
	out += payload;
	return out;
}

string buildClose(uint16_t code, const string& reason) {
	string payload;
	payload += static_cast<char>((code >> 8) & 0xFF);
	payload += static_cast<char>(code & 0xFF);
	payload += truncateUtf8(reason, maxControlPayload - 2);
	return buildFrame(OP_CLOSE, payload);
}

void Reader::append(const char* data, size_t len) {
	if(errored) {
		return;
	}
	// Drop what was consumed so the buffer only ever holds the unparsed rest.
	if(pos > 0 && (pos == buf.size() || pos > 64 * 1024)) {
		buf.erase(0, pos);
		pos = 0;
	}
	buf.append(data, len);
}

bool Reader::fail(Event& event, uint16_t code, const char* why) {
	errored = true;
	event = Event();
	event.type = Event::Type::Error;
	event.code = code;
	event.reason = why;
	buf.clear();
	pos = 0;
	message.clear();
	return true;
}

bool Reader::next(Event& event) {
	if(errored) {
		return false;
	}

	for(;;) {
		const size_t avail = buf.size() - pos;
		if(avail < 2) {
			return false;
		}

		const auto* p = reinterpret_cast<const unsigned char*>(buf.data() + pos);
		const bool fin = (p[0] & 0x80) != 0;
		const unsigned rsv = p[0] & 0x70;
		const auto op = static_cast<Opcode>(p[0] & 0x0F);
		const bool masked = (p[1] & 0x80) != 0;
		uint64_t len = p[1] & 0x7F;

		// The header is checked as far as it has arrived, so a bad one fails before any payload does.
		if(rsv != 0) {
			return fail(event, CloseCode::ProtocolError, "Reserved bits set");
		}

		const bool control = (op & 0x08) != 0;
		const bool known = op == OP_CONTINUATION || op == OP_TEXT || op == OP_BINARY ||
			op == OP_CLOSE || op == OP_PING || op == OP_PONG;
		if(!known) {
			return fail(event, CloseCode::ProtocolError, "Unknown opcode");
		}
		if(!masked) {
			return fail(event, CloseCode::ProtocolError, "Client frame is not masked");
		}
		if(control && !fin) {
			return fail(event, CloseCode::ProtocolError, "Fragmented control frame");
		}

		size_t headerLen = 2;
		if(len == 126) {
			if(avail < 4) {
				return false;
			}
			len = (static_cast<uint64_t>(p[2]) << 8) | p[3];
			if(len < 126) {
				return fail(event, CloseCode::ProtocolError, "Non-minimal length");
			}
			headerLen = 4;
		} else if(len == 127) {
			if(avail < 10) {
				return false;
			}
			len = 0;
			for(int i = 0; i < 8; ++i) {
				len = (len << 8) | p[2 + i];
			}
			if((len >> 63) != 0 || len < 65536) {
				return fail(event, CloseCode::ProtocolError, "Invalid length");
			}
			headerLen = 10;
		}

		if(control && len > maxControlPayload) {
			return fail(event, CloseCode::ProtocolError, "Control frame too long");
		}

		if(!control) {
			// A frame can't be larger than what the message may hold; check before reading it.
			if(len > maxMessage || message.size() > maxMessage - len) {
				return fail(event, CloseCode::TooBig, "Message too large");
			}
		}

		if(avail < headerLen + 4 || avail - headerLen - 4 < len) {
			return false;
		}

		const unsigned char* mask = p + headerLen;
		string payload(reinterpret_cast<const char*>(mask + 4), static_cast<size_t>(len));
		for(size_t i = 0; i < payload.size(); ++i) {
			payload[i] = static_cast<char>(static_cast<unsigned char>(payload[i]) ^ mask[i & 3]);
		}
		pos += headerLen + 4 + static_cast<size_t>(len);

		// Control frames may arrive in the middle of a fragmented message.
		if(control) {
			event = Event();
			if(op == OP_PING) {
				event.type = Event::Type::Ping;
				event.data = std::move(payload);
				return true;
			}
			if(op == OP_PONG) {
				event.type = Event::Type::Pong;
				event.data = std::move(payload);
				return true;
			}

			// Close
			event.type = Event::Type::Close;
			if(payload.empty()) {
				event.code = CloseCode::NoStatus;
				return true;
			}
			if(payload.size() == 1) {
				return fail(event, CloseCode::ProtocolError, "Close frame with a one-byte payload");
			}
			const uint16_t code = static_cast<uint16_t>((static_cast<unsigned char>(payload[0]) << 8) |
				static_cast<unsigned char>(payload[1]));
			if(!isValidCloseCode(code)) {
				return fail(event, CloseCode::ProtocolError, "Invalid close code");
			}
			event.code = code;
			event.reason = payload.substr(2);
			if(!isValidUtf8(event.reason)) {
				return fail(event, CloseCode::InvalidData, "Close reason is not UTF-8");
			}
			return true;
		}

		// Data frames
		if(op == OP_CONTINUATION) {
			if(!inMessage) {
				return fail(event, CloseCode::ProtocolError, "Continuation without a message");
			}
			message += payload;
		} else {
			if(inMessage) {
				return fail(event, CloseCode::ProtocolError, "A new message started before the last one ended");
			}
			inMessage = true;
			messageOp = op;
			message = std::move(payload);
		}

		if(!fin) {
			continue;
		}

		inMessage = false;
		event = Event();
		if(messageOp == OP_TEXT) {
			if(!isValidUtf8(message)) {
				return fail(event, CloseCode::InvalidData, "Text message is not UTF-8");
			}
			event.type = Event::Type::Text;
		} else {
			event.type = Event::Type::Binary;
		}
		event.data = std::move(message);
		message.clear();
		return true;
	}
}

}
}
}
