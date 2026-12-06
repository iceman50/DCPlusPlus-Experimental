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
#include <dcpp/web/server/WebTls.h>

#include <dcpp/core/crypto/CryptoManager.h>
#include <dcpp/core/io/File.h>

#include <algorithm>
#include <ctime>
#include <vector>

#include <openssl/bn.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

namespace dcpp {
namespace web {

namespace {

/** A year; the browsers' limit for trusted certificates is shorter, but this one is never trusted by a store. */
constexpr long validDays = 365;
/** Make a new certificate when fewer days than this are left. */
constexpr int renewBeforeDays = 30;

typedef std::unique_ptr< ::X509, decltype(&X509_free)> X509Ptr;
typedef std::unique_ptr< ::EVP_PKEY, decltype(&EVP_PKEY_free)> KeyPtr;

X509Ptr wrapX509(::X509* x) { return X509Ptr(x, &X509_free); }
KeyPtr wrapKey(::EVP_PKEY* k) { return KeyPtr(k, &EVP_PKEY_free); }

struct FileCloser {
	void operator()(FILE* f) const { if(f) fclose(f); }
};
typedef std::unique_ptr<FILE, FileCloser> FilePtr;

string opensslError() {
	char buf[256] = { 0 };
	const auto code = ERR_get_error();
	if(code == 0) {
		return string();
	}
	ERR_error_string_n(code, buf, sizeof(buf));
	ERR_clear_error();
	return buf;
}

/** Every certificate in a PEM file, the leaf first. */
std::vector<X509Ptr> readCertificates(const string& path) {
	std::vector<X509Ptr> certs;
	FilePtr f(dcpp_fopen(path.c_str(), "rb"));
	if(!f) {
		return certs;
	}
	for(;;) {
		auto x = wrapX509(PEM_read_X509(f.get(), nullptr, nullptr, nullptr));
		if(!x) {
			break;
		}
		certs.push_back(std::move(x));
	}
	// The error that ends the loop is the normal "no more PEM data".
	ERR_clear_error();
	return certs;
}

KeyPtr readKey(const string& path) {
	FilePtr f(dcpp_fopen(path.c_str(), "rb"));
	if(!f) {
		return wrapKey(nullptr);
	}
	// A password callback that gives up: an encrypted key is refused, never prompted for.
	auto k = wrapKey(PEM_read_PrivateKey(f.get(), nullptr, [](char*, int, int, void*) { return 0; }, nullptr));
	ERR_clear_error();
	return k;
}

string fingerprintOf(::X509* x) {
	unsigned char md[EVP_MAX_MD_SIZE];
	unsigned int n = 0;
	if(X509_digest(x, EVP_sha256(), md, &n) != 1) {
		return string();
	}
	static const char hex[] = "0123456789ABCDEF";
	string out;
	for(unsigned i = 0; i < n; ++i) {
		if(i > 0) {
			out += ':';
		}
		out += hex[md[i] >> 4];
		out += hex[md[i] & 0x0F];
	}
	return out;
}

bool validHostName(const string& h) {
	if(h.empty() || h.size() > 253) {
		return false;
	}
	for(unsigned char c: h) {
		if(!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) {
			return false;
		}
	}
	return true;
}

string localHostName() {
	char buf[256] = { 0 };
	if(::gethostname(buf, sizeof(buf) - 1) != 0) {
		return string();
	}
	return buf;
}

void addExtension(::X509* x, int nid, const char* value) {
	X509V3_CTX ctx;
	X509V3_set_ctx_nodb(&ctx);
	X509V3_set_ctx(&ctx, x, x, nullptr, nullptr, 0);
	auto* ext = X509V3_EXT_conf_nid(nullptr, &ctx, nid, value);
	if(!ext) {
		throw WebTlsException("Could not create a certificate extension: " + opensslError());
	}
	const int ok = X509_add_ext(x, ext, -1);
	X509_EXTENSION_free(ext);
	if(ok != 1) {
		throw WebTlsException("Could not add a certificate extension: " + opensslError());
	}
}

}

void WebTlsContext::generate(const string& certPath, const string& keyPath) {
	auto key = wrapKey(EVP_EC_gen("P-256"));
	if(!key) {
		throw WebTlsException("Could not generate a key: " + opensslError());
	}

	auto x = wrapX509(X509_new());
	if(!x) {
		throw WebTlsException("Could not create a certificate");
	}

#define WEBTLS_CHECK(expr) if(!(expr)) { throw WebTlsException(string("Certificate creation failed at ") + #expr + ": " + opensslError()); }

	WEBTLS_CHECK(X509_set_version(x.get(), 2) == 1);	// v3

	// A random 63-bit serial: positive, and unique enough that a renewed certificate never repeats one.
	{
		std::unique_ptr< ::BIGNUM, decltype(&BN_free)> bn(BN_new(), &BN_free);
		WEBTLS_CHECK(bn && BN_rand(bn.get(), 63, BN_RAND_TOP_ANY, BN_RAND_BOTTOM_ANY) == 1);
		WEBTLS_CHECK(BN_to_ASN1_INTEGER(bn.get(), X509_get_serialNumber(x.get())) != nullptr);
	}

	// Start an hour early so a client with a slightly slow clock still accepts it.
	WEBTLS_CHECK(X509_gmtime_adj(X509_getm_notBefore(x.get()), -3600) != nullptr);
	WEBTLS_CHECK(X509_gmtime_adj(X509_getm_notAfter(x.get()), 60L * 60 * 24 * validDays) != nullptr);
	WEBTLS_CHECK(X509_set_pubkey(x.get(), key.get()) == 1);

	::X509_NAME* name = X509_get_subject_name(x.get());
	WEBTLS_CHECK(X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC,
		reinterpret_cast<const unsigned char*>("DCPlusPlus (OSS/SelfSigned)"), -1, -1, 0) == 1);
	WEBTLS_CHECK(X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
		reinterpret_cast<const unsigned char*>("DC++ web server"), -1, -1, 0) == 1);
	WEBTLS_CHECK(X509_set_issuer_name(x.get(), name) == 1);

	string alt = "DNS:localhost,IP:127.0.0.1,IP:0:0:0:0:0:0:0:1";
	const auto host = localHostName();
	if(validHostName(host) && host != "localhost") {
		alt += ",DNS:" + host;
	}
	addExtension(x.get(), NID_basic_constraints, "critical,CA:FALSE");
	addExtension(x.get(), NID_key_usage, "critical,digitalSignature");
	addExtension(x.get(), NID_ext_key_usage, "serverAuth");
	addExtension(x.get(), NID_subject_alt_name, alt.c_str());

	WEBTLS_CHECK(X509_sign(x.get(), key.get(), EVP_sha256()) > 0);
#undef WEBTLS_CHECK

	File::ensureDirectory(keyPath);
	File::ensureDirectory(certPath);

	{
		FilePtr f(dcpp_fopen(keyPath.c_str(), "wb"));
		if(!f) {
			throw WebTlsException("Could not write the private key file " + keyPath);
		}
		if(PEM_write_PrivateKey(f.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1) {
			f.reset();
			File::deleteFile(keyPath);
			throw WebTlsException("Could not write the private key: " + opensslError());
		}
	}
	{
		FilePtr f(dcpp_fopen(certPath.c_str(), "wb"));
		if(!f || PEM_write_X509(f.get(), x.get()) != 1) {
			f.reset();
			File::deleteFile(certPath);
			File::deleteFile(keyPath);
			throw WebTlsException("Could not write the certificate file " + certPath);
		}
	}
}

int WebTlsContext::daysLeft(const string& certPath) {
	auto certs = readCertificates(certPath);
	if(certs.empty()) {
		return -100000;
	}
	int days = 0, secs = 0;
	std::unique_ptr< ASN1_TIME, decltype(&ASN1_TIME_free)> now(ASN1_TIME_set(nullptr, time(nullptr)), &ASN1_TIME_free);
	if(!now || ASN1_TIME_diff(&days, &secs, now.get(), X509_get0_notAfter(certs.front().get())) != 1) {
		return -100000;
	}
	// A negative number of days with leftover seconds still means it has expired.
	return days < 0 || secs < 0 ? std::min(days, -1) : days;
}

bool WebTlsContext::keyMatches(const string& certPath, const string& keyPath) {
	auto certs = readCertificates(certPath);
	auto key = readKey(keyPath);
	return !certs.empty() && key && X509_check_private_key(certs.front().get(), key.get()) == 1;
}

std::unique_ptr<WebTlsContext> WebTlsContext::create(const string& certPath, const string& keyPath, const string& generatedDir) {
	string cert = certPath, key = keyPath;
	bool useGenerated = false;

	if(cert.empty() && key.empty()) {
		useGenerated = true;
		cert = generatedDir + "web-server.crt";
		key = generatedDir + "web-server.key";

		if(File::getSize(cert) < 0 || File::getSize(key) < 0 || daysLeft(cert) < renewBeforeDays || !keyMatches(cert, key)) {
			generate(cert, key);
		}
	} else if(cert.empty() || key.empty()) {
		throw WebTlsException("Both a certificate file and a private key file are needed for the web server's TLS");
	}

	auto certs = readCertificates(cert);
	if(certs.empty()) {
		throw WebTlsException("No certificate could be read from " + cert);
	}
	auto pkey = readKey(key);
	if(!pkey) {
		throw WebTlsException("No usable private key could be read from " + key + " (encrypted keys are not supported)");
	}
	if(X509_check_private_key(certs.front().get(), pkey.get()) != 1) {
		ERR_clear_error();
		throw WebTlsException("The private key does not belong to the certificate");
	}

	std::unique_ptr<WebTlsContext> result(new WebTlsContext());
	result->context.reset(SSL_CTX_new(TLS_server_method()));
	::SSL_CTX* ctx = result->get();
	if(!ctx) {
		throw WebTlsException("Could not create the TLS context: " + opensslError());
	}

	SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
	SSL_CTX_set_options(ctx, SSL_OP_CIPHER_SERVER_PREFERENCE | SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION |
		SSL_OP_PRIORITIZE_CHACHA);
	// Forward secrecy and authenticated encryption only (TLS 1.3 suites are all of that kind).
	SSL_CTX_set_cipher_list(ctx, "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-RSA-AES256-GCM-SHA384:"
		"ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-GCM-SHA256:"
		"ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305");
	SSL_CTX_set_ciphersuites(ctx, "TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256:TLS_AES_128_GCM_SHA256");
	// The same key exchange preference as towards hubs, with the post-quantum hybrid first. A build of
	// OpenSSL without one of the groups skips it; if the whole list is refused the defaults stay.
	if(SSL_CTX_set1_groups_list(ctx, CryptoManager::keyExchangeGroups(false)) != 1) {
		ERR_clear_error();
	}
	SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);

	if(SSL_CTX_use_certificate(ctx, certs.front().get()) != 1) {
		throw WebTlsException("The certificate could not be used: " + opensslError());
	}
	// Intermediates are sent after the leaf; the context owns them once added.
	for(size_t i = 1; i < certs.size(); ++i) {
		if(SSL_CTX_add_extra_chain_cert(ctx, certs[i].get()) != 1) {
			throw WebTlsException("A chain certificate could not be used: " + opensslError());
		}
		certs[i].release();
	}
	if(SSL_CTX_use_PrivateKey(ctx, pkey.get()) != 1 || SSL_CTX_check_private_key(ctx) != 1) {
		throw WebTlsException("The private key could not be used: " + opensslError());
	}

	result->fingerprintText = fingerprintOf(certs.front().get());
	result->usedCertPath = cert;
	result->generated = useGenerated;
	return result;
}

}
}
