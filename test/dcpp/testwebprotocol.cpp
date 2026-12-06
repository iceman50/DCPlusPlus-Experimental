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

#include "testbase.h"

#include <string>
#include <vector>

#include <dcpp/web/server/HttpMessage.h>
#include <dcpp/web/server/HttpParser.h>
#include <dcpp/web/server/WebEncoding.h>
#include <dcpp/web/server/WebSocketCodec.h>

using namespace dcpp::web;
using std::string;

namespace {

/** Feed a whole request in one go and return the parser state. */
HttpParser::State parseAll(HttpParser& p, const string& s) {
	p.feed(s);
	return p.state();
}

string get(const string& path = "/", const string& extra = string()) {
	return "GET " + path + " HTTP/1.1\r\nHost: localhost\r\n" + extra + "\r\n";
}

string post(const string& body, const string& extra = string()) {
	return "POST /api/v1/x HTTP/1.1\r\nHost: localhost\r\nContent-Length: " + std::to_string(body.size()) + "\r\n" +
		extra + "\r\n" + body;
}

}

// ---- HTTP parser -------------------------------------------------------------------------------

TEST(webhttp, simple_get) {
	HttpParser p;
	ASSERT_EQ(HttpParser::State::Complete, parseAll(p, get("/api/v1/system/stats?x=1&y=2", "X-Test:  a b  \r\n")));
	const auto& r = p.request();
	EXPECT_EQ("GET", r.method);
	EXPECT_EQ("/api/v1/system/stats?x=1&y=2", r.target);
	EXPECT_EQ("/api/v1/system/stats", r.path);
	EXPECT_EQ("x=1&y=2", r.query);
	EXPECT_EQ(1, r.versionMinor);
	EXPECT_EQ("localhost", r.header("host"));
	EXPECT_EQ("a b", r.header("X-TEST"));
	EXPECT_TRUE(r.keepAlive);
	EXPECT_TRUE(r.body.empty());
}

TEST(webhttp, post_with_body_byte_by_byte_matches_whole) {
	const string body = "{\"username\":\"a\",\"password\":\"b\"}";
	const string raw = post(body);

	HttpParser whole;
	ASSERT_EQ(HttpParser::State::Complete, parseAll(whole, raw));

	HttpParser slow;
	for(char c: raw) {
		ASSERT_NE(HttpParser::State::Error, slow.state());
		slow.feed(&c, 1);
	}
	ASSERT_EQ(HttpParser::State::Complete, slow.state());
	EXPECT_EQ(whole.request().body, slow.request().body);
	EXPECT_EQ(body, slow.request().body);
}

TEST(webhttp, pipelined_requests_are_split) {
	const string a = get("/a");
	const string b = post("hi");
	const string both = a + b;

	HttpParser p;
	auto used = p.feed(both);
	ASSERT_TRUE(p.complete());
	EXPECT_EQ(a.size(), used);
	EXPECT_EQ("/a", p.request().path);

	p.reset();
	used = p.feed(both.data() + a.size(), both.size() - a.size());
	ASSERT_TRUE(p.complete());
	EXPECT_EQ(b.size(), used);
	EXPECT_EQ("hi", p.request().body);
}

TEST(webhttp, connection_handling) {
	{
		HttpParser p;
		ASSERT_TRUE(parseAll(p, get("/", "Connection: close\r\n")) == HttpParser::State::Complete);
		EXPECT_FALSE(p.request().keepAlive);
	}
	{
		HttpParser p;
		ASSERT_TRUE(parseAll(p, "GET / HTTP/1.0\r\n\r\n") == HttpParser::State::Complete);
		EXPECT_FALSE(p.request().keepAlive);
		EXPECT_EQ(0, p.request().versionMinor);
	}
	{
		HttpParser p;
		ASSERT_TRUE(parseAll(p, "GET / HTTP/1.0\r\nConnection: Keep-Alive\r\n\r\n") == HttpParser::State::Complete);
		EXPECT_TRUE(p.request().keepAlive);
	}
	{
		HttpParser p;
		ASSERT_TRUE(parseAll(p, get("/", "Connection: keep-alive, Upgrade\r\n")) == HttpParser::State::Complete);
		EXPECT_TRUE(p.request().headerHasToken("connection", "upgrade"));
	}
}

TEST(webhttp, leading_blank_lines_are_tolerated_a_few_times) {
	{
		HttpParser p;
		ASSERT_EQ(HttpParser::State::Complete, parseAll(p, "\r\n\r\n" + get("/ok")));
		EXPECT_EQ("/ok", p.request().path);
	}
	{
		HttpParser p;
		EXPECT_EQ(HttpParser::State::Error, parseAll(p, "\r\n\r\n\r\n\r\n" + get("/ok")));
		EXPECT_EQ(400, p.errorStatus());
	}
}

TEST(webhttp, chunked_body) {
	const string raw = "POST /x HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n"
		"5;name=value\r\nhello\r\n"
		"6\r\n world\r\n"
		"0\r\n"
		"Trailer-X: ignored\r\n"
		"\r\n";
	HttpParser p;
	ASSERT_EQ(HttpParser::State::Complete, parseAll(p, raw));
	EXPECT_EQ("hello world", p.request().body);

	HttpParser slow;
	for(char c: raw) {
		slow.feed(&c, 1);
	}
	ASSERT_TRUE(slow.complete());
	EXPECT_EQ("hello world", slow.request().body);
}

TEST(webhttp, chunked_errors) {
	const string head = "POST /x HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n";
	const std::vector<string> bad = {
		head + "zz\r\nab\r\n0\r\n\r\n",          // not hex
		head + "\r\nab\r\n0\r\n\r\n",            // empty size
		head + "11111111111111111\r\n",           // 17 digits
		head + "2\r\nabXX0\r\n\r\n",              // data not followed by CRLF
		head + "2\nab\r\n0\r\n\r\n",              // bare LF in the size line
		head + "2\r\nab\r\n0\r\nTrailer\n\r\n",   // bare LF in a trailer
	};
	for(const auto& s: bad) {
		HttpParser p;
		EXPECT_EQ(HttpParser::State::Error, parseAll(p, s)) << s;
		EXPECT_EQ(400, p.errorStatus()) << s;
	}
}

TEST(webhttp, body_limits) {
	HttpParser::Limits lim;
	{
		HttpParser p(lim, [](const HttpRequest&) { return size_t(10); });
		EXPECT_EQ(HttpParser::State::Error, parseAll(p, post("01234567890")));
		EXPECT_EQ(413, p.errorStatus());
	}
	{
		HttpParser p(lim, [](const HttpRequest&) { return size_t(10); });
		EXPECT_EQ(HttpParser::State::Complete, parseAll(p, post("0123456789")));
	}
	{
		// Chunked bodies are limited by what actually arrives.
		HttpParser p(lim, [](const HttpRequest&) { return size_t(8); });
		const string raw = "POST /x HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n5\r\nworld\r\n0\r\n\r\n";
		EXPECT_EQ(HttpParser::State::Error, parseAll(p, raw));
		EXPECT_EQ(413, p.errorStatus());
	}
	{
		// The limit decision can depend on the request.
		HttpParser p(lim, [](const HttpRequest& r) { return r.path == "/temp" ? size_t(100) : size_t(4); });
		EXPECT_EQ(HttpParser::State::Complete,
			parseAll(p, "POST /temp HTTP/1.1\r\nContent-Length: 20\r\n\r\n01234567890123456789"));
		HttpParser q(lim, [](const HttpRequest& r) { return r.path == "/temp" ? size_t(100) : size_t(4); });
		EXPECT_EQ(HttpParser::State::Error,
			parseAll(q, "POST /other HTTP/1.1\r\nContent-Length: 20\r\n\r\n01234567890123456789"));
	}
}

TEST(webhttp, request_smuggling_and_malformed_input_are_refused) {
	struct Case { string raw; int status; };
	const std::vector<Case> cases = {
		{ "GET / HTTP/1.1\nHost: h\n\n", 400 },                                          // bare LF
		{ "GET / HTTP/1.1\r\nHost: h\r\n Folded: x\r\n\r\n", 400 },                       // obs-fold
		{ "GET / HTTP/1.1\r\nHost : h\r\n\r\n", 400 },                                    // space before colon
		{ "GET / HTTP/1.1\r\nHost: h\r\nBad Name: x\r\n\r\n", 400 },
		{ "GET / HTTP/1.1\r\n: x\r\n\r\n", 400 },                                         // empty name
		{ "GET / HTTP/1.1\r\nHost\r\n\r\n", 400 },                                        // no colon
		{ "GET / HTTP/1.1\r\nX: a\x01" "b\r\n\r\n", 400 },                                // control char
		{ string("GET / HTTP/1.1\r\nX: a\0b\r\n\r\n", 26), 400 },                         // NUL
		{ "POST / HTTP/1.1\r\nContent-Length: 4\r\nContent-Length: 5\r\n\r\nabcde", 400 },
		{ "POST / HTTP/1.1\r\nContent-Length: 4, 4\r\n\r\nabcd", 400 },
		{ "POST / HTTP/1.1\r\nContent-Length: +4\r\n\r\nabcd", 400 },
		{ "POST / HTTP/1.1\r\nContent-Length: 4a\r\n\r\nabcd", 400 },
		{ "POST / HTTP/1.1\r\nContent-Length: -1\r\n\r\n", 400 },
		{ "POST / HTTP/1.1\r\nContent-Length: 99999999999999999999\r\n\r\n", 400 },
		{ "POST / HTTP/1.1\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 400 },
		{ "POST / HTTP/1.1\r\nTransfer-Encoding: gzip, chunked\r\n\r\n", 501 },
		{ "POST / HTTP/1.1\r\nTransfer-Encoding: gzip\r\n\r\n", 501 },
		{ "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\n\r\n", 400 },
		{ "POST / HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n", 400 },
		{ "GET / HTTP/2.0\r\n\r\n", 505 },
		{ "GET / HTTP/1.2\r\n\r\n", 505 },
		{ "GET / FTP/1.1\r\n\r\n", 400 },
		{ "GET /\r\n\r\n", 400 },
		{ "get / HTTP/1.1\r\n\r\n", 400 },                                                // lower-case method
		{ "GET  / HTTP/1.1\r\n\r\n", 400 },                                               // two spaces
		{ "GET http://x/ HTTP/1.1\r\n\r\n", 400 },                                        // absolute form
		{ "GET /a b HTTP/1.1\r\n\r\n", 400 },                                             // space in target
		{ "GET /a#frag HTTP/1.1\r\n\r\n", 400 },
		{ "GET /a\x7f HTTP/1.1\r\n\r\n", 400 },
		{ "GET / HTTP/1.1\r\nExpect: 200-ok\r\n\r\n", 400 },
		{ "GET / HTTP/1.1\r\nX: a\rb\r\n\r\n", 400 },                                     // lone CR
	};
	for(const auto& c: cases) {
		HttpParser p;
		EXPECT_EQ(HttpParser::State::Error, parseAll(p, c.raw)) << c.raw;
		EXPECT_EQ(c.status, p.errorStatus()) << c.raw;
	}
}

TEST(webhttp, size_limits) {
	{
		HttpParser p;
		EXPECT_EQ(HttpParser::State::Error, parseAll(p, "GET /" + string(9000, 'a') + " HTTP/1.1\r\n\r\n"));
		EXPECT_EQ(414, p.errorStatus());
	}
	{
		// A request line that never ends is stopped at the limit, not buffered forever.
		HttpParser p;
		string junk(20000, 'a');
		p.feed(junk);
		EXPECT_TRUE(p.failed());
		EXPECT_EQ(414, p.errorStatus());
	}
	{
		HttpParser p;
		string raw = "GET / HTTP/1.1\r\n";
		for(int i = 0; i < 2000; ++i) {
			raw += "X-" + std::to_string(i) + ": " + string(30, 'v') + "\r\n";
		}
		raw += "\r\n";
		EXPECT_EQ(HttpParser::State::Error, parseAll(p, raw));
		EXPECT_EQ(431, p.errorStatus());
	}
	{
		HttpParser p;
		string raw = "GET / HTTP/1.1\r\n";
		for(int i = 0; i < 101; ++i) {
			raw += "X: v\r\n";
		}
		raw += "\r\n";
		EXPECT_EQ(HttpParser::State::Error, parseAll(p, raw));
		EXPECT_EQ(431, p.errorStatus());
	}
}

TEST(webhttp, expect_continue) {
	HttpParser p;
	p.feed("POST /x HTTP/1.1\r\nHost: h\r\nContent-Length: 3\r\nExpect: 100-continue\r\n\r\n");
	ASSERT_EQ(HttpParser::State::Body, p.state());
	EXPECT_TRUE(p.takeContinueRequest());
	EXPECT_FALSE(p.takeContinueRequest());
	p.feed("abc");
	ASSERT_TRUE(p.complete());
	EXPECT_EQ("abc", p.request().body);

	// A body that is refused must not be answered with 100.
	HttpParser q(HttpParser::Limits(), [](const HttpRequest&) { return size_t(1); });
	q.feed("POST /x HTTP/1.1\r\nContent-Length: 3\r\nExpect: 100-continue\r\n\r\n");
	EXPECT_TRUE(q.failed());
	EXPECT_FALSE(q.takeContinueRequest());
}

TEST(webhttp, after_error_nothing_more_is_consumed) {
	HttpParser p;
	p.feed("GET / HTTP/9.9\r\n\r\n");
	ASSERT_TRUE(p.failed());
	EXPECT_EQ(size_t(0), p.feed("GET / HTTP/1.1\r\n\r\n"));
}

TEST(webhttp, no_body_for_zero_length) {
	HttpParser p;
	ASSERT_EQ(HttpParser::State::Complete, parseAll(p, "POST /x HTTP/1.1\r\nContent-Length: 0\r\n\r\n"));
	EXPECT_TRUE(p.request().body.empty());
	HttpParser q;
	ASSERT_EQ(HttpParser::State::Complete, parseAll(q, "POST /x HTTP/1.1\r\n\r\n"));
}

// ---- Messages and helpers -----------------------------------------------------------------------

TEST(webhttp, percent_decoding) {
	string out;
	ASSERT_TRUE(percentDecode("a%20b%2Fc", out));
	EXPECT_EQ("a b/c", out);
	ASSERT_TRUE(percentDecode("a+b", out));
	EXPECT_EQ("a+b", out);
	ASSERT_TRUE(percentDecode("a+b", out, true));
	EXPECT_EQ("a b", out);
	ASSERT_TRUE(percentDecode("%e4%bd%a0", out));
	EXPECT_EQ("\xe4\xbd\xa0", out);
	EXPECT_FALSE(percentDecode("%", out));
	EXPECT_FALSE(percentDecode("%4", out));
	EXPECT_FALSE(percentDecode("a%4", out));
	EXPECT_FALSE(percentDecode("%zz", out));
	EXPECT_FALSE(percentDecode("%4g", out));
	ASSERT_TRUE(percentDecode("", out));
	EXPECT_TRUE(out.empty());
	ASSERT_TRUE(percentDecode("%41", out));
	EXPECT_EQ("A", out);
}

TEST(webhttp, safe_relative_paths) {
	EXPECT_TRUE(isSafeRelativePath("index.html"));
	EXPECT_TRUE(isSafeRelativePath("static/js/main.abc.js"));
	EXPECT_TRUE(isSafeRelativePath("a..b/c"));
	EXPECT_FALSE(isSafeRelativePath(""));
	EXPECT_FALSE(isSafeRelativePath("../x"));
	EXPECT_FALSE(isSafeRelativePath("a/../x"));
	EXPECT_FALSE(isSafeRelativePath("a/.."));
	EXPECT_FALSE(isSafeRelativePath("./x"));
	EXPECT_FALSE(isSafeRelativePath("a\\b"));
	EXPECT_FALSE(isSafeRelativePath("C:/x"));
	EXPECT_FALSE(isSafeRelativePath("file.txt:stream"));
	EXPECT_FALSE(isSafeRelativePath(string("a\0b", 3)));
	EXPECT_FALSE(isSafeRelativePath("a\nb"));
}

TEST(webhttp, response_serialization) {
	HttpResponse r;
	r.status = 200;
	r.addHeader("Content-Type", "application/json");
	r.addHeader("Content-Length", "999");     // ignored: the length is always ours
	r.addHeader("Connection", "keep-alive");   // ignored too
	r.body = "{}";
	EXPECT_EQ("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 2\r\n\r\n{}", r.serialize());

	r.close = true;
	EXPECT_NE(string::npos, r.serialize().find("Connection: close\r\n"));

	HttpResponse nc;
	nc.status = 204;
	nc.body = "ignored";
	EXPECT_EQ("HTTP/1.1 204 No Content\r\n\r\n", nc.serialize());

	HttpResponse head;
	head.status = 200;
	head.body = "abcd";
	head.headOnly = true;
	EXPECT_EQ("HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\n", head.serialize());
}

// ---- Encoding helpers ---------------------------------------------------------------------------

TEST(webencoding, base64_rfc4648_vectors) {
	const std::vector<std::pair<string, string>> v = {
		{ "", "" }, { "f", "Zg==" }, { "fo", "Zm8=" }, { "foo", "Zm9v" },
		{ "foob", "Zm9vYg==" }, { "fooba", "Zm9vYmE=" }, { "foobar", "Zm9vYmFy" },
	};
	for(const auto& p: v) {
		EXPECT_EQ(p.second, base64Encode(p.first));
		string out;
		ASSERT_TRUE(base64Decode(p.second, out)) << p.second;
		EXPECT_EQ(p.first, out);
	}
	string binary;
	for(int i = 0; i < 256; ++i) binary += static_cast<char>(i);
	string out;
	ASSERT_TRUE(base64Decode(base64Encode(binary), out));
	EXPECT_EQ(binary, out);
}

TEST(webencoding, base64_rejects_bad_input) {
	string out;
	for(const char* bad: { "Zg=", "Zg", "Z===", "====", "Zm9v!", "Zm 9v", "Zm9v\n", "Zh==", "Zm9=", "Zg=a", "=Zg=", "Zg==Zg==" }) {
		EXPECT_FALSE(base64Decode(bad, out)) << bad;
	}
}

TEST(webencoding, sha1_vectors) {
	auto hex = [](const string& d) {
		static const char h[] = "0123456789abcdef";
		string s;
		for(unsigned char c: d) { s += h[c >> 4]; s += h[c & 15]; }
		return s;
	};
	EXPECT_EQ("a9993e364706816aba3e25717850c26c9cd0d89d", hex(sha1("abc")));
	EXPECT_EQ("da39a3ee5e6b4b0d3255bfef95601890afd80709", hex(sha1("")));
}

TEST(webencoding, utf8_validation) {
	EXPECT_TRUE(isValidUtf8(""));
	EXPECT_TRUE(isValidUtf8("plain ascii"));
	EXPECT_TRUE(isValidUtf8("\xc3\xa9"));                 // e acute
	EXPECT_TRUE(isValidUtf8("\xe2\x82\xac"));             // euro sign
	EXPECT_TRUE(isValidUtf8("\xf0\x9f\x98\x80"));         // emoji
	EXPECT_TRUE(isValidUtf8("\xf4\x8f\xbf\xbf"));         // U+10FFFF
	EXPECT_FALSE(isValidUtf8("\xc3"));                    // truncated
	EXPECT_FALSE(isValidUtf8("\xe2\x82"));
	EXPECT_FALSE(isValidUtf8("\xf0\x9f\x98"));
	EXPECT_FALSE(isValidUtf8("\x80"));                    // stray continuation
	EXPECT_FALSE(isValidUtf8("\xc0\xaf"));                // overlong '/'
	EXPECT_FALSE(isValidUtf8("\xe0\x80\xaf"));            // overlong
	EXPECT_FALSE(isValidUtf8("\xf0\x80\x80\xaf"));        // overlong
	EXPECT_FALSE(isValidUtf8("\xed\xa0\x80"));            // surrogate
	EXPECT_FALSE(isValidUtf8("\xf4\x90\x80\x80"));        // above U+10FFFF
	EXPECT_FALSE(isValidUtf8("\xf8\x88\x80\x80\x80"));    // 5-byte form
	EXPECT_FALSE(isValidUtf8("\xff"));
	EXPECT_FALSE(isValidUtf8("a\xc3" "b"));               // continuation missing
}

TEST(webencoding, truncate_utf8_keeps_sequences_whole) {
	EXPECT_EQ("abc", truncateUtf8("abc", 10));
	EXPECT_EQ("ab", truncateUtf8("abcd", 2));
	const string s = "a\xc3\xa9" "b";   // a, e-acute, b
	EXPECT_EQ("a\xc3\xa9", truncateUtf8(s, 3));
	EXPECT_EQ("a", truncateUtf8(s, 2));  // would split the e-acute
	EXPECT_EQ("", truncateUtf8("\xe2\x82\xac", 2));
}

TEST(webencoding, uuid_and_secure_equals) {
	const auto a = randomUuid();
	const auto b = randomUuid();
	EXPECT_NE(a, b);
	ASSERT_EQ(size_t(36), a.size());
	EXPECT_EQ('-', a[8]);
	EXPECT_EQ('-', a[13]);
	EXPECT_EQ('-', a[18]);
	EXPECT_EQ('-', a[23]);
	EXPECT_EQ('4', a[14]);
	EXPECT_NE(string::npos, string("89ab").find(a[19]));

	EXPECT_TRUE(secureEquals("abc", "abc"));
	EXPECT_FALSE(secureEquals("abc", "abd"));
	EXPECT_FALSE(secureEquals("abc", "abcd"));
	EXPECT_FALSE(secureEquals("", "a"));
	EXPECT_TRUE(secureEquals("", ""));
}

// ---- WebSocket codec ----------------------------------------------------------------------------

namespace {

using namespace dcpp::web::ws;

/** A frame as a client sends it: always masked. */
string clientFrame(uint8_t firstByte, const string& payload, const uint8_t mask[4], bool forceLen = false, size_t forcedLenBytes = 0) {
	string out;
	out += static_cast<char>(firstByte);
	const size_t n = payload.size();
	if(forceLen && forcedLenBytes == 2) {
		out += static_cast<char>(0x80 | 126);
		out += static_cast<char>((n >> 8) & 0xFF);
		out += static_cast<char>(n & 0xFF);
	} else if(forceLen && forcedLenBytes == 8) {
		out += static_cast<char>(0x80 | 127);
		for(int shift = 56; shift >= 0; shift -= 8) out += static_cast<char>((uint64_t(n) >> shift) & 0xFF);
	} else if(n <= 125) {
		out += static_cast<char>(0x80 | n);
	} else if(n <= 0xFFFF) {
		out += static_cast<char>(0x80 | 126);
		out += static_cast<char>((n >> 8) & 0xFF);
		out += static_cast<char>(n & 0xFF);
	} else {
		out += static_cast<char>(0x80 | 127);
		for(int shift = 56; shift >= 0; shift -= 8) out += static_cast<char>((uint64_t(n) >> shift) & 0xFF);
	}
	for(int i = 0; i < 4; ++i) out += static_cast<char>(mask[i]);
	for(size_t i = 0; i < n; ++i) out += static_cast<char>(static_cast<uint8_t>(payload[i]) ^ mask[i & 3]);
	return out;
}

const uint8_t kMask[4] = { 0x37, 0xfa, 0x21, 0x3d };

string textFrame(const string& s) { return clientFrame(0x81, s, kMask); }

}

TEST(webws, accept_key_from_rfc) {
	EXPECT_EQ("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", acceptKey("dGhlIHNhbXBsZSBub25jZQ=="));
	EXPECT_TRUE(isValidClientKey("dGhlIHNhbXBsZSBub25jZQ=="));
	EXPECT_FALSE(isValidClientKey("dGhlIHNhbXBsZSBub25jZQ="));
	EXPECT_FALSE(isValidClientKey("short"));
	EXPECT_FALSE(isValidClientKey(string(24, '!')));
	EXPECT_FALSE(isValidClientKey("dGhlIHNhbXBsZSBub25jZQ==="));
}

TEST(webws, masked_text_example_from_rfc) {
	// RFC 6455 section 5.7: a masked "Hello".
	const unsigned char raw[] = { 0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58 };
	Reader r;
	r.append(reinterpret_cast<const char*>(raw), sizeof(raw));
	Event e;
	ASSERT_TRUE(r.next(e));
	EXPECT_TRUE(e.type == Event::Type::Text);
	EXPECT_EQ("Hello", e.data);
	EXPECT_FALSE(r.next(e));
}

TEST(webws, byte_by_byte_and_pipelined) {
	const string a = textFrame("one");
	const string b = textFrame(string(300, 'x'));    // 16-bit length
	const string c = textFrame(string(70000, 'y'));   // 64-bit length
	const string all = a + b + c;

	Reader r;
	std::vector<string> got;
	for(char ch: all) {
		r.append(&ch, 1);
		Event e;
		while(r.next(e)) {
			ASSERT_TRUE(e.type == Event::Type::Text);
			got.push_back(e.data);
		}
	}
	ASSERT_EQ(size_t(3), got.size());
	EXPECT_EQ("one", got[0]);
	EXPECT_EQ(string(300, 'x'), got[1]);
	EXPECT_EQ(string(70000, 'y'), got[2]);

	Reader whole;
	whole.append(all);
	Event e;
	int n = 0;
	while(whole.next(e)) ++n;
	EXPECT_EQ(3, n);
}

TEST(webws, fragmented_message_with_ping_between) {
	string raw;
	raw += clientFrame(0x01, "Hel", kMask);          // text, not final
	raw += clientFrame(0x89, "p", kMask);            // ping
	raw += clientFrame(0x00, "lo ", kMask);          // continuation
	raw += clientFrame(0x80, "world", kMask);        // final continuation
	Reader r;
	r.append(raw);
	Event e;
	ASSERT_TRUE(r.next(e));
	EXPECT_TRUE(e.type == Event::Type::Ping);
	EXPECT_EQ("p", e.data);
	ASSERT_TRUE(r.next(e));
	EXPECT_TRUE(e.type == Event::Type::Text);
	EXPECT_EQ("Hello world", e.data);
}

TEST(webws, utf8_split_across_fragments_is_valid) {
	// A euro sign cut in the middle is fine as long as the whole message is valid.
	string raw = clientFrame(0x01, "\xe2\x82", kMask) + clientFrame(0x80, "\xac", kMask);
	Reader r;
	r.append(raw);
	Event e;
	ASSERT_TRUE(r.next(e));
	EXPECT_TRUE(e.type == Event::Type::Text);
	EXPECT_EQ("\xe2\x82\xac", e.data);
}

TEST(webws, binary_and_pong_and_close) {
	Reader r;
	r.append(clientFrame(0x82, string("\x00\x01\xff", 3), kMask));
	r.append(clientFrame(0x8A, "x", kMask));
	string closePayload;
	closePayload += static_cast<char>(0x03);
	closePayload += static_cast<char>(0xE8);   // 1000
	closePayload += "bye";
	r.append(clientFrame(0x88, closePayload, kMask));
	Event e;
	ASSERT_TRUE(r.next(e));
	EXPECT_TRUE(e.type == Event::Type::Binary);
	EXPECT_EQ(string("\x00\x01\xff", 3), e.data);
	ASSERT_TRUE(r.next(e));
	EXPECT_TRUE(e.type == Event::Type::Pong);
	ASSERT_TRUE(r.next(e));
	EXPECT_TRUE(e.type == Event::Type::Close);
	EXPECT_EQ(1000, e.code);
	EXPECT_EQ("bye", e.reason);
}

TEST(webws, close_without_status) {
	Reader r;
	r.append(clientFrame(0x88, "", kMask));
	Event e;
	ASSERT_TRUE(r.next(e));
	EXPECT_TRUE(e.type == Event::Type::Close);
	EXPECT_EQ(1005, e.code);
}

TEST(webws, protocol_violations_fail_the_reader) {
	struct Case { string raw; uint16_t code; };
	const string unmasked = string("\x81\x02" "hi", 4);
	const std::vector<Case> cases = {
		{ unmasked, 1002 },                                                       // client frame not masked
		{ clientFrame(0xC1, "x", kMask), 1002 },                                  // RSV1
		{ clientFrame(0xA1, "x", kMask), 1002 },                                  // RSV2
		{ clientFrame(0x93, "x", kMask), 1002 },                                  // RSV3 + opcode 3
		{ clientFrame(0x83, "x", kMask), 1002 },                                  // reserved data opcode
		{ clientFrame(0x8B, "x", kMask), 1002 },                                  // reserved control opcode
		{ clientFrame(0x09, "x", kMask), 1002 },                                  // fragmented ping
		{ clientFrame(0x08, "", kMask), 1002 },                                   // fragmented close
		{ clientFrame(0x89, string(126, 'x'), kMask, true, 2), 1002 },            // control frame > 125
		{ clientFrame(0x80, "x", kMask), 1002 },                                  // continuation first
		{ clientFrame(0x01, "a", kMask) + clientFrame(0x01, "b", kMask), 1002 },  // new message inside one
		{ clientFrame(0x81, "a", kMask, true, 2), 1002 },                         // non-minimal 16-bit length
		{ clientFrame(0x81, string(200, 'a'), kMask, true, 8), 1002 },            // non-minimal 64-bit length
		{ clientFrame(0x88, "x", kMask), 1002 },                                  // close with a single byte
		{ clientFrame(0x88, string("\x03\xed", 2), kMask), 1002 },                // close code 1005 sent on the wire
	};
	for(size_t i = 0; i < cases.size(); ++i) {
		Reader r;
		r.append(cases[i].raw);
		Event e;
		ASSERT_TRUE(r.next(e)) << i;
		EXPECT_TRUE(e.type == Event::Type::Error) << i;
		EXPECT_EQ(cases[i].code, e.code) << i;
		EXPECT_TRUE(r.failed());
		EXPECT_FALSE(r.next(e));
		r.append(textFrame("after"));
		EXPECT_FALSE(r.next(e)) << "a failed reader stays failed";
	}
	{
		Reader r;
		r.append(clientFrame(0x88, string("\x03\xf7", 2), kMask));   // 1015
		Event e;
		ASSERT_TRUE(r.next(e));
		EXPECT_TRUE(e.type == Event::Type::Error);
	}
	{
		Reader r;
		r.append(clientFrame(0x88, string("\x03\xf6", 2), kMask));   // 1014 is valid
		Event e;
		ASSERT_TRUE(r.next(e));
		EXPECT_TRUE(e.type == Event::Type::Close);
	}
}

TEST(webws, invalid_utf8_is_refused) {
	{
		Reader r;
		r.append(clientFrame(0x81, "\xc3\x28", kMask));
		Event e;
		ASSERT_TRUE(r.next(e));
		EXPECT_TRUE(e.type == Event::Type::Error);
		EXPECT_EQ(1007, e.code);
	}
	{
		Reader r;
		r.append(clientFrame(0x81, "\xe2\x82", kMask));   // truncated at the end of the message
		Event e;
		ASSERT_TRUE(r.next(e));
		EXPECT_EQ(1007, e.code);
	}
	{
		Reader r;
		string payload;
		payload += static_cast<char>(0x03);
		payload += static_cast<char>(0xE8);
		payload += "\xff";
		r.append(clientFrame(0x88, payload, kMask));
		Event e;
		ASSERT_TRUE(r.next(e));
		EXPECT_EQ(1007, e.code);
	}
	{
		// Binary messages are not checked.
		Reader r;
		r.append(clientFrame(0x82, "\xff\xfe", kMask));
		Event e;
		ASSERT_TRUE(r.next(e));
		EXPECT_TRUE(e.type == Event::Type::Binary);
	}
}

TEST(webws, message_size_limit_applies_before_reading_the_payload) {
	{
		Reader r(100);
		// Only the header of a 1 MB frame has arrived; the reader must already refuse it.
		string header;
		header += static_cast<char>(0x81);
		header += static_cast<char>(0x80 | 127);
		const uint64_t n = 1024 * 1024;
		for(int shift = 56; shift >= 0; shift -= 8) header += static_cast<char>((n >> shift) & 0xFF);
		r.append(header);
		Event e;
		ASSERT_TRUE(r.next(e));
		EXPECT_TRUE(e.type == Event::Type::Error);
		EXPECT_EQ(1009, e.code);
	}
	{
		// Fragments add up.
		Reader r(100);
		r.append(clientFrame(0x01, string(60, 'a'), kMask));
		r.append(clientFrame(0x80, string(60, 'b'), kMask));
		Event e;
		ASSERT_TRUE(r.next(e));
		EXPECT_TRUE(e.type == Event::Type::Error);
		EXPECT_EQ(1009, e.code);
	}
	{
		// The 64-bit length with the top bit set is refused as malformed, not as large.
		Reader r;
		string header;
		header += static_cast<char>(0x81);
		header += static_cast<char>(0x80 | 127);
		header += static_cast<char>(0x80);
		for(int i = 0; i < 7; ++i) header += '\0';
		r.append(header);
		Event e;
		ASSERT_TRUE(r.next(e));
		EXPECT_EQ(1002, e.code);
	}
	{
		Reader r(100);
		r.append(textFrame(string(100, 'a')));
		Event e;
		ASSERT_TRUE(r.next(e));
		EXPECT_TRUE(e.type == Event::Type::Text);
	}
}

TEST(webws, server_frames) {
	EXPECT_EQ(string("\x81\x02" "hi", 4), buildFrame(OP_TEXT, "hi"));
	EXPECT_EQ(string("\x89\x00", 2), buildFrame(OP_PING, ""));
	{
		const auto f = buildFrame(OP_TEXT, string(300, 'x'));
		ASSERT_EQ(size_t(304), f.size());
		EXPECT_EQ(char(0x81), f[0]);
		EXPECT_EQ(char(126), f[1]);
		EXPECT_EQ(char(0x01), f[2]);
		EXPECT_EQ(char(0x2C), f[3]);
	}
	{
		const auto f = buildFrame(OP_BINARY, string(70000, 'x'));
		ASSERT_EQ(size_t(70010), f.size());
		EXPECT_EQ(char(127), f[1]);
		// 70000 = 0x00011170, big-endian in f[2..9]
		EXPECT_EQ(char(0x00), f[2]);
		EXPECT_EQ(char(0x01), f[7]);
		EXPECT_EQ(char(0x11), f[8]);
		EXPECT_EQ(char(0x70), f[9]);
	}
	{
		const auto f = buildClose(1001, "going away");
		EXPECT_EQ(char(0x88), f[0]);
		EXPECT_EQ(char(12), f[1]);
		EXPECT_EQ(char(0x03), f[2]);
		EXPECT_EQ(char(0xE9), f[3]);
		EXPECT_EQ("going away", f.substr(4));
	}
	{
		// A long reason is cut so the control frame stays legal.
		const auto f = buildClose(1000, string(500, 'r'));
		EXPECT_EQ(size_t(2 + 125), f.size());
	}
}
