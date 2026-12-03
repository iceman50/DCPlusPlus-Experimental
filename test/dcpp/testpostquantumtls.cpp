// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
// TLS 1.3 key exchange: the hybrid of X25519 and ML-KEM-768 is negotiated between two copies of the client, classical
// peers still connect, the user can require the hybrid for private channels, and a peer that does not answer the larger
// first handshake message gets classical groups only for a while.
#include "testbase.h"

#ifdef _WIN32

#include <chrono>
#include <filesystem>
#include <thread>

#include <dcpp/connection/socket/SSLSocket.h>
#include <dcpp/core/crypto/CryptoManager.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/util/Util.h>

using namespace dcpp;

namespace {

struct TestTLS :
	SSLSocket
{
	using SSLSocket::SSLSocket;
	using SSLSocket::noteFailedFirstAnswer;
};

constexpr const char* LOOPBACK = "127.0.0.1";

// Drive both ends of a real loopback handshake without helper threads; false if either end fails.
bool handshake(TestTLS& client, TestTLS& server) {
	Socket listener(Socket::TYPE_TCP);
	listener.setV4only(true);
	listener.setLocalIp4(LOOPBACK);
	const auto port = listener.listen("0");
	client.setV4only(true);
	client.Socket::connect(LOOPBACK, port, "");
	if(!listener.wait(5000, true, false).first)
		throw std::runtime_error("TLS test accept timeout");
	if(!client.Socket::waitConnected(5000))
		throw std::runtime_error("TLS test connect timeout");

	server.accept(listener);
	bool a = false, b = false;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	try {
		while(std::chrono::steady_clock::now() < deadline) {
			if(!a)
				a = client.waitConnected(0);
			if(!b)
				b = server.waitAccepted(0);
			if(a && b)
				return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	} catch(const SocketException&) {
		return false;
	}
	return false;
}

} // namespace

class postquantumtls : public ::testing::Test {
protected:
	std::filesystem::path base;

	void SetUp() override {
		WSADATA data {};
		ASSERT_EQ(0, WSAStartup(MAKEWORD(2, 2), &data));
		base = std::filesystem::current_path() / "build" / ("dcpp-pq-tls-" + std::to_string(GetCurrentProcessId()));
		std::filesystem::remove_all(base);
		std::filesystem::create_directories(base);
		Util::PathsMap paths;
		for(int path = 0; path < Util::PATH_LAST; ++path)
			paths[static_cast<Util::Paths>(path)] = base.u8string() + PATH_SEPARATOR;
		Util::initialize(paths);
		SettingsManager::newInstance();
		LogManager::newInstance();
		TimerManager::newInstance();
		ClientManager::newInstance();
		CryptoManager::newInstance();
		SettingsManager::getInstance()->set(SettingsManager::TLS_CERTIFICATE_FILE, (base / "local.crt").u8string());
		SettingsManager::getInstance()->set(SettingsManager::TLS_PRIVATE_KEY_FILE, (base / "local.key").u8string());
		CryptoManager::getInstance()->loadCertificates();
		ASSERT_TRUE(CryptoManager::getInstance()->TLSOk());
		CryptoManager::forgetPostQuantumAvoided();
	}

	void TearDown() override {
		CryptoManager::forgetPostQuantumAvoided();
		CryptoManager::deleteInstance();
		ClientManager::deleteInstance();
		TimerManager::getInstance()->shutdown();
		TimerManager::deleteInstance();
		LogManager::deleteInstance();
		SettingsManager::deleteInstance();
		WSACleanup();
		std::filesystem::remove_all(base);
	}

	static SSL_CTX* serverContext() { return CryptoManager::getInstance()->getSSLContext(CryptoManager::SSL_SERVER); }

	// A client and a server over loopback, with the server's groups and highest TLS version as given.
	struct Pair {
		bool connected = false;
		bool clientPq = false, serverPq = false, clientPrivate = false, serverPrivate = false;
		string clientInfo, serverInfo, clientCipher;
	};

	Pair connect(const char* serverGroups = nullptr, int serverMaxVersion = 0) {
		auto context = serverContext();
		if(serverGroups)
			EXPECT_EQ(1, SSL_CTX_set1_groups_list(context, serverGroups));
		if(serverMaxVersion)
			EXPECT_EQ(1, SSL_CTX_set_max_proto_version(context, serverMaxVersion));
		TestTLS client(CryptoManager::SSL_CLIENT, true, "", ""), server(CryptoManager::SSL_SERVER, true, "", "");
		Pair result;
		result.connected = handshake(client, server);
		if(result.connected) {
			result.clientPq = client.isPostQuantum();
			result.serverPq = server.isPostQuantum();
			result.clientPrivate = client.isPrivateTransferSecure();
			result.serverPrivate = server.isPrivateTransferSecure();
			result.clientInfo = client.getTlsInfo();
			result.serverInfo = server.getTlsInfo();
			result.clientCipher = client.getCipherName();
		}
		// Back to what the manager had set.
		EXPECT_EQ(1, SSL_CTX_set1_groups_list(context, CryptoManager::keyExchangeGroups(false)));
		EXPECT_EQ(1, SSL_CTX_set_max_proto_version(context, 0));
		return result;
	}
};

TEST_F(postquantumtls, two_copies_of_the_client_agree_their_keys_with_the_x25519_mlkem768_hybrid) {
	const auto result = connect();
	ASSERT_TRUE(result.connected);
	EXPECT_TRUE(result.clientPq);
	EXPECT_TRUE(result.serverPq);
	for(const auto& info : { result.clientInfo, result.serverInfo }) {
		EXPECT_NE(string::npos, info.find("TLSv1.3")) << info;
		EXPECT_NE(string::npos, info.find("X25519MLKEM768")) << info;
		EXPECT_NE(string::npos, info.find("post-quantum")) << info;
	}
	// The cipher name stays what it was.
	EXPECT_EQ(string::npos, result.clientCipher.find("MLKEM"));
	EXPECT_NE(string::npos, result.clientInfo.find(result.clientCipher));
}

TEST_F(postquantumtls, a_peer_with_classical_groups_only_still_connects_and_it_is_said_so) {
	const auto result = connect("X25519:secp256r1");
	ASSERT_TRUE(result.connected);
	EXPECT_FALSE(result.clientPq);
	EXPECT_FALSE(result.serverPq);
	EXPECT_NE(string::npos, result.clientInfo.find("TLSv1.3")) << result.clientInfo;
	EXPECT_NE(string::npos, result.clientInfo.find("x25519")) << result.clientInfo;
	EXPECT_EQ(string::npos, result.clientInfo.find("post-quantum")) << result.clientInfo;
}

TEST_F(postquantumtls, a_peer_with_only_p256_connects_too) {
	const auto result = connect("secp256r1");
	ASSERT_TRUE(result.connected);
	EXPECT_FALSE(result.clientPq);
	EXPECT_NE(string::npos, result.clientInfo.find("secp256r1")) << result.clientInfo;
}

TEST_F(postquantumtls, tls_1_2_has_no_post_quantum_key_exchange) {
	const auto result = connect(nullptr, TLS1_2_VERSION);
	ASSERT_TRUE(result.connected);
	EXPECT_FALSE(result.clientPq);
	EXPECT_FALSE(result.serverPq);
	EXPECT_NE(string::npos, result.clientInfo.find("TLSv1.2")) << result.clientInfo;
	EXPECT_EQ(string::npos, result.clientInfo.find("post-quantum")) << result.clientInfo;
}

TEST_F(postquantumtls, a_plain_connection_has_nothing_to_report) {
	Socket plain(Socket::TYPE_TCP);
	EXPECT_EQ("", plain.getTlsInfo());
	EXPECT_FALSE(plain.isPostQuantum());
	TestTLS unconnected(CryptoManager::SSL_CLIENT, true, "", "");
	EXPECT_EQ("", unconnected.getTlsInfo());
	EXPECT_FALSE(unconnected.isPostQuantum());
	EXPECT_FALSE(unconnected.isPrivateTransferSecure());
}

TEST_F(postquantumtls, requiring_it_refuses_private_channels_that_used_a_classical_exchange) {
	auto settings = SettingsManager::getInstance();
	EXPECT_FALSE(settings->get(SettingsManager::REQUIRE_PQ_PRIVATE)) << "off by default";

	// Off: classical and hybrid private channels are both allowed.
	auto classical = connect("X25519:secp256r1");
	ASSERT_TRUE(classical.connected);
	EXPECT_TRUE(classical.clientPrivate);
	EXPECT_TRUE(classical.serverPrivate);
	auto hybrid = connect();
	ASSERT_TRUE(hybrid.connected);
	EXPECT_TRUE(hybrid.clientPrivate);

	// On: only the hybrid is.
	settings->set(SettingsManager::REQUIRE_PQ_PRIVATE, true);
	classical = connect("X25519:secp256r1");
	ASSERT_TRUE(classical.connected) << "the connection itself is not refused, the private use of it is";
	EXPECT_FALSE(classical.clientPrivate);
	EXPECT_FALSE(classical.serverPrivate);
	auto tls12 = connect(nullptr, TLS1_2_VERSION);
	ASSERT_TRUE(tls12.connected);
	EXPECT_FALSE(tls12.clientPrivate);
	hybrid = connect();
	ASSERT_TRUE(hybrid.connected);
	EXPECT_TRUE(hybrid.clientPrivate);
	EXPECT_TRUE(hybrid.serverPrivate);

	// And off again.
	settings->set(SettingsManager::REQUIRE_PQ_PRIVATE, false);
	classical = connect("X25519:secp256r1");
	EXPECT_TRUE(classical.clientPrivate);
}

TEST_F(postquantumtls, the_group_lists_put_the_hybrid_first_and_the_classical_list_has_none) {
	const string full = CryptoManager::keyExchangeGroups(false);
	const string classical = CryptoManager::keyExchangeGroups(true);
	EXPECT_EQ(0u, full.find("?*X25519MLKEM768")) << full;
	EXPECT_LT(full.find("MLKEM768"), full.find("X25519:"));
	EXPECT_EQ(string::npos, classical.find("MLKEM")) << classical;
	EXPECT_NE(string::npos, classical.find("X25519"));
	EXPECT_NE(string::npos, classical.find("secp256r1"));
	// Everything else is the same, so classical peers behave the same either way.
	EXPECT_NE(string::npos, classical.find("secp384r1"));
	EXPECT_NE(string::npos, full.find("secp384r1"));

	// Both are accepted by the library in use.
	ssl::SSL_CTX context(SSL_CTX_new(TLS_client_method()));
	ASSERT_TRUE(context);
	EXPECT_EQ(1, SSL_CTX_set1_groups_list(context, full.c_str()));
	EXPECT_EQ(1, SSL_CTX_set1_groups_list(context, classical.c_str()));
}

TEST_F(postquantumtls, post_quantum_groups_are_told_from_classical_ones_by_name) {
	EXPECT_TRUE(CryptoManager::isPostQuantumGroup("X25519MLKEM768"));
	EXPECT_TRUE(CryptoManager::isPostQuantumGroup("SecP256r1MLKEM768"));
	EXPECT_TRUE(CryptoManager::isPostQuantumGroup("SecP384r1MLKEM1024"));
	EXPECT_TRUE(CryptoManager::isPostQuantumGroup("MLKEM768"));
	EXPECT_FALSE(CryptoManager::isPostQuantumGroup("x25519"));
	EXPECT_FALSE(CryptoManager::isPostQuantumGroup("secp256r1"));
	EXPECT_FALSE(CryptoManager::isPostQuantumGroup("ffdhe2048"));
	EXPECT_FALSE(CryptoManager::isPostQuantumGroup(""));
}

TEST_F(postquantumtls, an_address_is_avoided_for_an_hour_and_then_forgotten) {
	const uint64_t start = 5000;
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum("192.0.2.1", start));
	CryptoManager::avoidPostQuantumFor("192.0.2.1", start);
	EXPECT_TRUE(CryptoManager::avoidsPostQuantum("192.0.2.1", start));
	EXPECT_TRUE(CryptoManager::avoidsPostQuantum("192.0.2.1", start + CryptoManager::PQ_AVOID_TIME - 1));
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum("192.0.2.1", start + CryptoManager::PQ_AVOID_TIME));
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum("192.0.2.2", start)) << "only that address";
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum("", start));

	CryptoManager::avoidPostQuantumFor("", start);
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum("", start)) << "an unknown address is not remembered";

	// A later failure extends it.
	CryptoManager::avoidPostQuantumFor("192.0.2.1", start + 1000);
	EXPECT_TRUE(CryptoManager::avoidsPostQuantum("192.0.2.1", start + CryptoManager::PQ_AVOID_TIME));
	CryptoManager::forgetPostQuantumAvoided();
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum("192.0.2.1", start));
}

TEST_F(postquantumtls, the_avoided_addresses_are_bounded_and_the_oldest_makes_room) {
	for(int i = 0; i < 1000; ++i)
		CryptoManager::avoidPostQuantumFor("10.1." + std::to_string(i / 250) + "." + std::to_string(i % 250), 1000 + i);
	// The most recent ones are kept, the earliest are gone.
	EXPECT_TRUE(CryptoManager::avoidsPostQuantum("10.1.3.249", 1000 + 999));
	EXPECT_TRUE(CryptoManager::avoidsPostQuantum("10.1.3.0", 1000 + 999));
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum("10.1.0.0", 1000 + 999));
	// Expired entries go first.
	CryptoManager::avoidPostQuantumFor("203.0.113.9", 1000 + 999 + CryptoManager::PQ_AVOID_TIME);
	EXPECT_TRUE(CryptoManager::avoidsPostQuantum("203.0.113.9", 1000 + 999 + CryptoManager::PQ_AVOID_TIME));
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum("10.1.3.249", 1000 + 999 + CryptoManager::PQ_AVOID_TIME));
}

namespace {

// A peer that takes the connection, reads the first handshake message and hangs up, as an old middlebox or server that
// can't cope with it does. Returns once the client has failed.
struct HangUp {
	Socket listener { Socket::TYPE_TCP };
	string port;

	HangUp() {
		listener.setV4only(true);
		listener.setLocalIp4(LOOPBACK);
		port = listener.listen("0");
	}

	// The client's connect attempt; returns the error text, empty if it was not refused.
	string attempt(TestTLS& client) {
		client.setV4only(true);
		client.Socket::connect(LOOPBACK, port, "");
		if(!listener.wait(5000, true, false).first)
			throw std::runtime_error("accept timeout");
		Socket peer(Socket::TYPE_TCP);
		peer.accept(listener);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		bool hungUp = false;
		while(std::chrono::steady_clock::now() < deadline) {
			try {
				if(client.waitConnected(0))
					return "";
			} catch(const SocketException& e) {
				return e.getError().empty() ? "failed" : e.getError();
			}
			if(!hungUp) {
				char buffer[4096];
				if(peer.wait(0, true, false).first) {
					// The first message, then the connection is closed.
					if(peer.read(buffer, sizeof(buffer)) > 0) {
						peer.disconnect();
						hungUp = true;
					}
				}
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		throw std::runtime_error("the client never failed");
	}
};

}

TEST_F(postquantumtls, a_peer_that_hangs_up_on_the_first_message_gets_classical_groups_next_time) {
	HangUp hangUp;
	{
		TestTLS client(CryptoManager::SSL_CLIENT, true, "", "");
		EXPECT_NE("", hangUp.attempt(client));
	}
	EXPECT_TRUE(CryptoManager::avoidsPostQuantum(LOOPBACK, GET_TICK())) << "that address is remembered";

	// The next connection to it offers no post-quantum group, though the server could do one.
	TestTLS client(CryptoManager::SSL_CLIENT, true, "", ""), server(CryptoManager::SSL_SERVER, true, "", "");
	ASSERT_TRUE(handshake(client, server));
	EXPECT_FALSE(client.isPostQuantum());
	EXPECT_FALSE(server.isPostQuantum());
	EXPECT_NE(string::npos, client.getTlsInfo().find("x25519")) << client.getTlsInfo();
}

TEST_F(postquantumtls, other_addresses_keep_the_post_quantum_groups) {
	CryptoManager::avoidPostQuantumFor("192.0.2.77", GET_TICK());
	TestTLS client(CryptoManager::SSL_CLIENT, true, "", ""), server(CryptoManager::SSL_SERVER, true, "", "");
	ASSERT_TRUE(handshake(client, server));
	EXPECT_TRUE(client.isPostQuantum());
}

TEST_F(postquantumtls, nothing_is_avoided_while_the_user_requires_post_quantum_key_exchange) {
	SettingsManager::getInstance()->set(SettingsManager::REQUIRE_PQ_PRIVATE, true);
	HangUp hangUp;
	TestTLS client(CryptoManager::SSL_CLIENT, true, "", "");
	EXPECT_NE("", hangUp.attempt(client));
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum(LOOPBACK, GET_TICK()));
}

TEST_F(postquantumtls, a_failure_after_the_peer_answered_says_nothing_about_the_first_message) {
	// The server answers, and then the client refuses its certificate: not a problem of the key exchange.
	TestTLS client(CryptoManager::SSL_CLIENT, false, "SHA256/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", "hub.test"),
		server(CryptoManager::SSL_SERVER, true, "", "");
	EXPECT_FALSE(handshake(client, server));
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum(LOOPBACK, GET_TICK()));
}

TEST_F(postquantumtls, a_silent_peer_counts_but_a_finished_handshake_or_a_server_does_not) {
	// A peer that takes the connection and never answers (the first message may have been dropped on its way).
	Socket listener(Socket::TYPE_TCP);
	listener.setV4only(true);
	listener.setLocalIp4(LOOPBACK);
	const auto port = listener.listen("0");
	TestTLS silent(CryptoManager::SSL_CLIENT, true, "", "");
	silent.setV4only(true);
	silent.Socket::connect(LOOPBACK, port, "");
	ASSERT_TRUE(listener.wait(5000, true, false).first);
	Socket peer(Socket::TYPE_TCP);
	peer.accept(listener);
	for(int i = 0; i < 20; ++i) {
		EXPECT_FALSE(silent.waitConnected(0));
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum(LOOPBACK, GET_TICK())) << "not yet: the peer has had no time";
	silent.noteFailedFirstAnswer(true);
	EXPECT_TRUE(CryptoManager::avoidsPostQuantum(LOOPBACK, GET_TICK()));

	// A handshake that finished is not a failure to answer.
	CryptoManager::forgetPostQuantumAvoided();
	TestTLS client(CryptoManager::SSL_CLIENT, true, "", ""), server(CryptoManager::SSL_SERVER, true, "", "");
	ASSERT_TRUE(handshake(client, server));
	client.noteFailedFirstAnswer(false);
	server.noteFailedFirstAnswer(false);
	EXPECT_FALSE(CryptoManager::avoidsPostQuantum(LOOPBACK, GET_TICK()));
}

#endif
