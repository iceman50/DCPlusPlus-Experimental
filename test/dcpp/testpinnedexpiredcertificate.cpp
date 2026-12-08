// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
// A hub whose certificate has expired but whose keyprint is the pinned one is let through, whatever "allow untrusted
// hubs" says (the pin names that very certificate); an expired certificate with no pin, or with another pin, is not.
#include "testbase.h"

#ifdef _WIN32

#include <chrono>
#include <ctime>
#include <filesystem>
#include <thread>

#include <dcpp/connection/socket/SSLSocket.h>
#include <dcpp/core/crypto/CryptoManager.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/util/Util.h>

#include <openssl/x509v3.h>

using namespace dcpp;

namespace {

using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using Cert = std::unique_ptr<X509, decltype(&X509_free)>;

struct TestTLS :
	SSLSocket
{
	using SSLSocket::SSLSocket;
};

// A self-signed certificate that is valid from two years ago until `validForSeconds` from now (negative: expired).
Cert selfSigned(EVP_PKEY* key, long validForSeconds, bool authority = false) {
	Cert cert(X509_new(), X509_free);
	X509_set_version(cert.get(), X509_VERSION_3);
	ASN1_INTEGER_set(X509_get_serialNumber(cert.get()), 1);
	X509_gmtime_adj(X509_getm_notBefore(cert.get()), -2 * 365 * 86400L);
	X509_gmtime_adj(X509_getm_notAfter(cert.get()), validForSeconds);
	X509_set_pubkey(cert.get(), key);
	auto name = X509_get_subject_name(cert.get());
	X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("DCDev"), -1, -1, 0);
	X509_set_issuer_name(cert.get(), name);
	if(authority) {
		auto* constraints = BASIC_CONSTRAINTS_new();
		constraints->ca = 0xff;
		X509_add1_ext_i2d(cert.get(), NID_basic_constraints, constraints, 1, 0);
		BASIC_CONSTRAINTS_free(constraints);
	}
	X509_sign(cert.get(), key, EVP_sha256());
	return cert;
}

// A certificate for `key` signed by `caKey` (issuer `ca`), valid until `validForSeconds` from now.
Cert signedBy(EVP_PKEY* key, X509* ca, EVP_PKEY* caKey, long validForSeconds) {
	Cert cert(X509_new(), X509_free);
	X509_set_version(cert.get(), X509_VERSION_3);
	ASN1_INTEGER_set(X509_get_serialNumber(cert.get()), 2);
	X509_gmtime_adj(X509_getm_notBefore(cert.get()), -2 * 365 * 86400L);
	X509_gmtime_adj(X509_getm_notAfter(cert.get()), validForSeconds);
	X509_set_pubkey(cert.get(), key);
	X509_NAME_add_entry_by_txt(X509_get_subject_name(cert.get()), "O", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("Hub"), -1, -1, 0);
	X509_set_issuer_name(cert.get(), X509_get_subject_name(ca));
	X509_sign(cert.get(), caKey, EVP_sha256());
	return cert;
}

string keyprintOf(X509* cert) {
	return CryptoManager::keyprintToString(ssl::X509_digest(cert, EVP_sha256()));
}

// Drive both ends of a real loopback handshake without helper threads; false if either end fails.
bool handshake(TestTLS& client, TestTLS& server) {
	Socket listener(Socket::TYPE_TCP);
	listener.setV4only(true);
	listener.setLocalIp4("127.0.0.1");
	const auto port = listener.listen("0");
	client.setV4only(true);
	client.Socket::connect("127.0.0.1", port, "");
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

class pinnedexpiredcertificate : public ::testing::Test {
protected:
	std::filesystem::path base;

	void SetUp() override {
		WSADATA data {};
		ASSERT_EQ(0, WSAStartup(MAKEWORD(2, 2), &data));
		base = std::filesystem::current_path() / "build" / ("dcpp-expired-cert-" + std::to_string(GetCurrentProcessId()));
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
	}

	void TearDown() override {
		CryptoManager::deleteInstance();
		ClientManager::deleteInstance();
		TimerManager::getInstance()->shutdown();
		TimerManager::deleteInstance();
		LogManager::deleteInstance();
		SettingsManager::deleteInstance();
		WSACleanup();
		std::filesystem::remove_all(base);
	}

	// The hub presents `cert`; returns the connection result seen by a client that pins `pin` (empty: no pin).
	struct Outcome {
		bool connected;
		bool trusted;
		bool expired;
		time_t expiredAt;
		bool mismatch;
	};

	Outcome connect(X509* cert, EVP_PKEY* key, const string& pin, bool allowUntrusted, X509* chainCert = nullptr) {
		auto serverContext = CryptoManager::getInstance()->getSSLContext(CryptoManager::SSL_SERVER);
		EXPECT_EQ(1, SSL_CTX_use_certificate(serverContext, cert));
		EXPECT_EQ(1, SSL_CTX_use_PrivateKey(serverContext, key));
		SSL_CTX_clear_chain_certs(serverContext);
		if(chainCert) {
			X509_up_ref(chainCert);
			EXPECT_EQ(1, SSL_CTX_add_extra_chain_cert(serverContext, chainCert));
		}
		TestTLS client(CryptoManager::SSL_CLIENT, allowUntrusted, pin, "hub.test"), server(CryptoManager::SSL_SERVER, true, "", "");
		Outcome outcome { handshake(client, server), false, false, 0, false };
		outcome.mismatch = client.isKeyprintMismatch();
		if(outcome.connected) {
			outcome.trusted = client.isTrusted();
			outcome.expired = client.getExpiredCertificate(outcome.expiredAt);
		}
		return outcome;
	}
};

TEST_F(pinnedexpiredcertificate, a_pinned_certificate_that_has_expired_is_accepted_even_when_untrusted_hubs_are_refused) {
	Key key(EVP_EC_gen("P-256"), EVP_PKEY_free);
	ASSERT_TRUE(key);
	const auto cert = selfSigned(key.get(), -3 * 86400L);
	const auto result = connect(cert.get(), key.get(), keyprintOf(cert.get()), false);
	ASSERT_TRUE(result.connected);
	// It is not shown as trusted, and the expiry is available so that the hub can say so.
	EXPECT_FALSE(result.trusted);
	ASSERT_TRUE(result.expired);
	EXPECT_NEAR(static_cast<double>(std::time(nullptr) - 3 * 86400L), static_cast<double>(result.expiredAt), 5.0);
}

TEST_F(pinnedexpiredcertificate, the_same_when_untrusted_hubs_are_allowed) {
	Key key(EVP_EC_gen("P-256"), EVP_PKEY_free);
	ASSERT_TRUE(key);
	const auto cert = selfSigned(key.get(), -86400L);
	const auto result = connect(cert.get(), key.get(), keyprintOf(cert.get()), true);
	ASSERT_TRUE(result.connected);
	EXPECT_TRUE(result.expired);
}

TEST_F(pinnedexpiredcertificate, an_expired_certificate_with_another_pin_is_refused) {
	Key key(EVP_EC_gen("P-256"), EVP_PKEY_free), other(EVP_EC_gen("P-256"), EVP_PKEY_free);
	ASSERT_TRUE(key && other);
	const auto cert = selfSigned(key.get(), -3 * 86400L), otherCert = selfSigned(other.get(), -3 * 86400L);
	for(const bool allowUntrusted : { false, true }) {
		SCOPED_TRACE(allowUntrusted);
		const auto result = connect(cert.get(), key.get(), keyprintOf(otherCert.get()), allowUntrusted);
		EXPECT_FALSE(result.connected) << "a keyprint that does not match must never be let through";
		// The hub says why it isn't connected.
		EXPECT_TRUE(result.mismatch);
	}
}

TEST_F(pinnedexpiredcertificate, a_pin_on_the_issuer_does_not_excuse_an_expired_certificate_it_issued) {
	Key caKey(EVP_EC_gen("P-256"), EVP_PKEY_free), key(EVP_EC_gen("P-256"), EVP_PKEY_free);
	ASSERT_TRUE(caKey && key);
	const auto ca = selfSigned(caKey.get(), 30 * 86400L, true);
	const auto expired = signedBy(key.get(), ca.get(), caKey.get(), -3 * 86400L);
	const auto valid = signedBy(key.get(), ca.get(), caKey.get(), 30 * 86400L);
	// The pin names the issuer, not the hub's certificate: a valid certificate it issued passes, an expired one does not.
	EXPECT_TRUE(connect(valid.get(), key.get(), keyprintOf(ca.get()), false, ca.get()).connected);
	EXPECT_FALSE(connect(expired.get(), key.get(), keyprintOf(ca.get()), false, ca.get()).connected);
	// Pinning the expired certificate itself is what lets it through.
	EXPECT_TRUE(connect(expired.get(), key.get(), keyprintOf(expired.get()), false, ca.get()).connected);
}

TEST_F(pinnedexpiredcertificate, an_expired_certificate_without_a_pin_follows_allow_untrusted) {
	Key key(EVP_EC_gen("P-256"), EVP_PKEY_free);
	ASSERT_TRUE(key);
	const auto cert = selfSigned(key.get(), -3 * 86400L);
	EXPECT_FALSE(connect(cert.get(), key.get(), "", false).connected);
	EXPECT_TRUE(connect(cert.get(), key.get(), "", true).connected);
}

TEST_F(pinnedexpiredcertificate, a_pinned_certificate_that_is_valid_reports_no_expiry) {
	Key key(EVP_EC_gen("P-256"), EVP_PKEY_free);
	ASSERT_TRUE(key);
	const auto cert = selfSigned(key.get(), 30 * 86400L);
	const auto result = connect(cert.get(), key.get(), keyprintOf(cert.get()), false);
	ASSERT_TRUE(result.connected);
	EXPECT_FALSE(result.expired);
}

#endif
