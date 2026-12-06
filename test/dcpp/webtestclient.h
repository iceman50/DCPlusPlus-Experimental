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

// A small blocking HTTP and WebSocket client for the web server tests.
#ifndef DCPLUSPLUS_TEST_WEB_CLIENT_H
#define DCPLUSPLUS_TEST_WEB_CLIENT_H

#include "testbase.h"

#include <chrono>
#include <functional>
#include <memory>
#include <string>

#include <dcpp/connection/socket/SSLSocket.h>
#include <dcpp/core/crypto/CryptoManager.h>

namespace webtest {

using namespace dcpp;
using clock_type = std::chrono::steady_clock;

// A client socket, plain or TLS, with blocking helpers that give up after a time limit.
struct WebClient {
	std::unique_ptr<Socket> sock;
	string buf;
	bool eof = false;

	bool open(const string& port, bool tls) {
		if(tls) {
			sock.reset(new SSLSocket(CryptoManager::SSL_CLIENT, true, "", ""));
		} else {
			sock.reset(new Socket(Socket::TYPE_TCP));
		}
		sock->setV4only(true);
		sock->connect("127.0.0.1", port, "");
		const auto deadline = clock_type::now() + std::chrono::seconds(10);
		while(clock_type::now() < deadline) {
			if(sock->waitConnected(50)) {
				return true;
			}
		}
		return false;
	}

	void write(const string& data) {
		size_t done = 0;
		const auto deadline = clock_type::now() + std::chrono::seconds(10);
		while(done < data.size() && clock_type::now() < deadline) {
			if(!sock->wait(50, false, true).second) {
				continue;
			}
			const int n = sock->write(data.data() + done, static_cast<int>(data.size() - done));
			if(n > 0) {
				done += static_cast<size_t>(n);
			}
		}
		ASSERT_EQ(data.size(), done);
	}

	// Read what is there for up to `ms`; false once the peer has closed the connection.
	bool pump(int ms) {
		if(eof) {
			return false;
		}
		try {
			if(!sock->wait(ms, true, false).first) {
				return true;
			}
			char tmp[16384];
			const int n = sock->read(tmp, sizeof(tmp));
			if(n == 0) {
				eof = true;
				return false;
			}
			if(n > 0) {
				buf.append(tmp, static_cast<size_t>(n));
			}
		} catch(const SocketException&) {
			eof = true;
			return false;
		}
		return true;
	}

	bool waitFor(const std::function<bool ()>& done, int ms) {
		const auto deadline = clock_type::now() + std::chrono::milliseconds(ms);
		while(!done()) {
			if(clock_type::now() > deadline) {
				return false;
			}
			if(!pump(25) && !done()) {
				return false;
			}
		}
		return true;
	}

	// One complete HTTP response (headers and Content-Length body) taken out of the buffer.
	bool readResponse(string& head, string& body, int ms = 5000) {
		if(!waitFor([&] { return buf.find("\r\n\r\n") != string::npos; }, ms)) {
			return false;
		}
		const auto end = buf.find("\r\n\r\n") + 4;
		head = buf.substr(0, end);
		size_t length = 0;
		auto p = head.find("Content-Length: ");
		if(p != string::npos) {
			length = static_cast<size_t>(std::stoul(head.substr(p + 16)));
		}
		if(!waitFor([&] { return buf.size() >= end + length; }, ms)) {
			return false;
		}
		body = buf.substr(end, length);
		buf.erase(0, end + length);
		return true;
	}

	struct Frame {
		uint8_t op = 0;
		string payload;
	};

	bool readFrame(Frame& f, int ms = 5000) {
		size_t headerLen = 0, len = 0;
		const auto have = [&] {
			if(buf.size() < 2) {
				return false;
			}
			len = static_cast<uint8_t>(buf[1]) & 0x7f;
			headerLen = 2;
			if(len == 126) {
				if(buf.size() < 4) {
					return false;
				}
				len = (static_cast<uint8_t>(buf[2]) << 8) | static_cast<uint8_t>(buf[3]);
				headerLen = 4;
			} else if(len == 127) {
				if(buf.size() < 10) {
					return false;
				}
				len = 0;
				for(int i = 0; i < 8; ++i) {
					len = (len << 8) | static_cast<uint8_t>(buf[2 + i]);
				}
				headerLen = 10;
			}
			return buf.size() >= headerLen + len;
		};
		if(!waitFor(have, ms)) {
			return false;
		}
		f.op = static_cast<uint8_t>(buf[0]) & 0x0f;
		f.payload = buf.substr(headerLen, len);
		buf.erase(0, headerLen + len);
		return true;
	}

	void writeFrame(uint8_t op, const string& payload) {
		string out;
		out += static_cast<char>(0x80 | op);
		if(payload.size() < 126) {
			out += static_cast<char>(0x80 | payload.size());
		} else if(payload.size() < 65536) {
			out += static_cast<char>(0x80 | 126);
			out += static_cast<char>(payload.size() >> 8);
			out += static_cast<char>(payload.size() & 0xff);
		} else {
			out += static_cast<char>(0x80 | 127);
			for(int i = 7; i >= 0; --i) {
				out += static_cast<char>((static_cast<uint64_t>(payload.size()) >> (8 * i)) & 0xff);
			}
		}
		const char mask[4] = { 0x12, 0x34, 0x56, 0x78 };
		out.append(mask, 4);
		for(size_t i = 0; i < payload.size(); ++i) {
			out += static_cast<char>(payload[i] ^ mask[i % 4]);
		}
		write(out);
	}

	bool upgrade(const string& path = "/ws") {
		write("GET " + path + " HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
			"Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
		string head, body;
		if(!readResponse(head, body)) {
			return false;
		}
		return head.compare(0, 12, "HTTP/1.1 101") == 0 &&
			head.find("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != string::npos;
	}
};


} // namespace webtest

#endif
