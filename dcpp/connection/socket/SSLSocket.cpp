/*
 * Copyright (C) 2001-2025 Jacek Sieka, arnetheduck on gmail point com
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
#include <dcpp/connection/socket/SSLSocket.h>

#include <dcpp/core/header/format.h>
#include <dcpp/core/crypto/CryptoManager.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/settings/SettingsManager.h>

#include <openssl/err.h>
#ifdef _WIN32
#define CERT_CHAIN_PARA_HAS_EXTRA_FIELDS
#include <wincrypt.h>
#undef X509_NAME
#endif

namespace dcpp {

namespace {

// How long a peer may stay silent after the first handshake message before it is taken not to cope with it (the
// whole connection attempt gets 30 seconds).
constexpr uint64_t FIRST_ANSWER_TIMEOUT = 10000;

}

bool SSLSocket::isPrivateTransferSecure() const noexcept {
	if(!ssl || !SSL_is_init_finished(ssl) || SSL_version(ssl) < TLS1_2_VERSION || SSL_session_reused(ssl) ||
		SSL_get_early_data_status(ssl) == SSL_EARLY_DATA_ACCEPTED)
		return false;

	// TLS 1.2 testing compatibility keeps forward secrecy and authenticated
	// encryption. Shared contexts also allow CBC for ordinary connections.
	const auto cipher = SSL_get_current_cipher(ssl);
	if(!cipher || !SSL_CIPHER_is_aead(cipher) ||
		(SSL_version(ssl) == TLS1_2_VERSION && SSL_CIPHER_get_kx_nid(cipher) != NID_kx_ecdhe))
		return false;

	// Private chats and Private Send can be limited to key exchanges a quantum computer can't undo later.
	if(SETTING(REQUIRE_PQ_PRIVATE) && !isPostQuantum())
		return false;

	auto certificate = SSL_get1_peer_certificate(ssl);
	const bool present = certificate != nullptr;
	X509_free(certificate);
	return present;
}

SSLSocket::SSLSocket(CryptoManager::SSLContext context, bool allowUntrusted, const string& expKP, const string& hostName_) : SSLSocket(context, hostName_) {
	verifyData.reset(new CryptoManager::SSLVerifyData(allowUntrusted, expKP));
}

SSLSocket::SSLSocket(CryptoManager::SSLContext context, const string& hostName_) : Socket(TYPE_TCP), ctx(NULL), ssl(NULL), verifyData(nullptr), hostName(hostName_) {
	http = context == CryptoManager::SSL_HTTP;
	ctx = http ? CryptoManager::getHttpContext() : CryptoManager::getInstance()->getSSLContext(context);
}

void SSLSocket::connect(const string& aIp, const string& aPort) {
	Socket::connect(aIp, aPort);

	waitConnected(0);
}

bool SSLSocket::waitConnected(uint32_t millis) {
	if(!ssl) {
		if(!Socket::waitConnected(millis)) {
			return false;
		}
		ssl.reset(SSL_new(ctx));
		if(!ssl)
			checkSSL(-1);

		if(http) {
			SSL_set_verify(ssl, SSL_VERIFY_PEER, nullptr);
			if(hostName.empty() || SSL_set1_host(ssl, hostName.c_str()) != 1)
				throw SSLSocketException("Could not configure HTTPS certificate identity verification");
		} else if(!verifyData) {
			SSL_set_verify(ssl, SSL_VERIFY_NONE, NULL);
		} else SSL_set_ex_data(ssl, CryptoManager::idxVerifyData, verifyData.get());

		if (!hostName.empty()) {
			// Set the hostname for certain servers that have more than one hostname; in this case the client has to tell 
			// the server the exact hostname it is trying to connect to, so that the server can provide the right SSL certificate.
			// See https://github.com/openssl/openssl/issues/7147
			
			SSL_set_tlsext_host_name(ssl, hostName.c_str());
		}

		checkSSL(SSL_set_fd(ssl, getSock()));

		// Hubs and peers, not the web servers HTTPS downloads go to.
		if(!http && CryptoManager::avoidsPostQuantum(getIp(), GET_TICK())) {
			// Not an error if this fails: the groups of the context stay in use.
			if(SSL_set1_groups_list(ssl, CryptoManager::keyExchangeGroups(true)) == 1) {
				classicalOnly = true;
			} else {
				ERR_clear_error();
			}
		}
		handshakeStart = GET_TICK();
	}

	if(SSL_is_init_finished(ssl)) {
		return true;
	}

	while(true) {
		int ret = SSL_is_server(ssl) ? SSL_accept(ssl) : SSL_connect(ssl);
		if(ret == 1) {
			dcdebug("Connected to SSL server using %s as %s\n",
				SSL_get_cipher(ssl), SSL_is_server(ssl) ? "server" : "client");
			return true;
		}
		bool ready;
		try {
			ready = waitWant(ret, millis);
		} catch(const SocketException&) {
			noteFailedFirstAnswer(false);
			throw;
		}
		if(!ready) {
			// A first message of 1.5 KB that is dropped on its way leaves no error, only silence.
			if(GET_TICK() - handshakeStart >= FIRST_ANSWER_TIMEOUT) {
				noteFailedFirstAnswer(true);
			}
			return false;
		}
	}
}

void SSLSocket::noteFailedFirstAnswer(bool timedOut) noexcept {
	if(http || !ssl || SSL_is_server(ssl) || classicalOnly || avoidanceNoted) {
		return;
	}
	// A user who requires a post-quantum key exchange doesn't get a connection without one.
	if(SETTING(REQUIRE_PQ_PRIVATE)) {
		return;
	}
	// Only a peer that never answered the first message says anything about the size of that message:
	// a failed certificate check or a refused cipher comes after its answer.
	const auto state = SSL_get_state(ssl);
	if(state != TLS_ST_CW_CLNT_HELLO && state != TLS_ST_CR_SRVR_HELLO) {
		return;
	}
	const auto& ip = getIp();
	if(ip.empty()) {
		return;
	}
	avoidanceNoted = true;
	CryptoManager::avoidPostQuantumFor(ip, GET_TICK());
	if(auto log = LogManager::getInstance()) {
		log->message(str(F_("The TLS handshake with %1% got no answer to the post-quantum key exchange (%2%); connections to it in the next hour offer only classical key exchange") %
			ip % (timedOut ? _("timed out") : _("connection closed"))), LogMessage::SEV_WARNING, _("Security"));
	}
}

void SSLSocket::verifyHttpRevocation() {
#ifdef _WIN32
	if(!http || !ssl || !SSL_is_init_finished(ssl))
		throw SSLSocketException("HTTPS revocation check requires an authenticated TLS connection");
	// OpenSSL has already checked trust, purpose, validity and hostname. Use
	// crypt32 for the revocation lookup formerly requested by plugin downloads.
	// Restrict retrieval time so offline CRL/OCSP responders cannot stall shutdown.
	auto store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
	if(!store) throw SSLSocketException("Could not create HTTPS revocation store");
	PCCERT_CONTEXT leaf = nullptr;
	PCCERT_CHAIN_CONTEXT chain = nullptr;
	auto peers = SSL_get_peer_cert_chain(ssl);
	bool valid = peers && sk_X509_num(peers) > 0;
	for(int i = 0; valid && i < sk_X509_num(peers); ++i) {
		unsigned char* encoded = nullptr;
		const auto length = i2d_X509(sk_X509_value(peers, i), &encoded);
		valid = length > 0 && CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, encoded,
			static_cast<DWORD>(length), CERT_STORE_ADD_ALWAYS, i == 0 ? &leaf : nullptr);
		OPENSSL_free(encoded);
	}
	CERT_CHAIN_PARA parameters {};
	parameters.cbSize = sizeof(parameters);
	parameters.dwUrlRetrievalTimeout = 5000;
	valid = valid && CertGetCertificateChain(nullptr, leaf, nullptr, store, &parameters,
		CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT | CERT_CHAIN_REVOCATION_ACCUMULATIVE_TIMEOUT, nullptr, &chain);
	if(valid) valid = !(chain->TrustStatus.dwErrorStatus &
		(CERT_TRUST_IS_REVOKED | CERT_TRUST_REVOCATION_STATUS_UNKNOWN | CERT_TRUST_IS_OFFLINE_REVOCATION));
	if(chain) CertFreeCertificateChain(chain);
	if(leaf) CertFreeCertificateContext(leaf);
	CertCloseStore(store, 0);
	if(!valid) throw SSLSocketException("HTTPS certificate revocation check failed");
#else
	throw SSLSocketException("HTTPS certificate revocation checking is unavailable on this platform");
#endif
}

uint16_t SSLSocket::accept(const Socket& listeningSocket) {
	auto ret = Socket::accept(listeningSocket);

	waitAccepted(0);

	return ret;
}

bool SSLSocket::waitAccepted(uint32_t millis) {
	if(!ssl) {
		if(!Socket::waitAccepted(millis)) {
			return false;
		}
		ssl.reset(SSL_new(ctx));
		if(!ssl)
			checkSSL(-1);

		if(!verifyData) {
			SSL_set_verify(ssl, SSL_VERIFY_NONE, NULL);
		} else SSL_set_ex_data(ssl, CryptoManager::idxVerifyData, verifyData.get());

		checkSSL(SSL_set_fd(ssl, getSock()));
	}

	if(SSL_is_init_finished(ssl)) {
		return true;
	}

	while(true) {
		int ret = SSL_accept(ssl);
		if(ret == 1) {
			dcdebug("Connected to SSL client using %s\n", SSL_get_cipher(ssl));
			return true;
		}
		if(!waitWant(ret, millis)) {
			return false;
		}
	}
}

bool SSLSocket::waitWant(int ret, uint32_t millis) {
	int err = SSL_get_error(ssl, ret);
	switch(err) {
	case SSL_ERROR_WANT_READ:
		return wait(millis, true, false).first;
	case SSL_ERROR_WANT_WRITE:
		// A nonblocking TLS handshake may need the socket's write side. Waiting for
		// readability here stalls ADCS logins whenever OpenSSL returns WANT_WRITE.
		return wait(millis, false, true).second;
	// Check if this is a fatal error...
	default: checkSSL(ret);
	}
	dcdebug("SSL: Unexpected fallthrough");
	// There was no error?
	return true;
}

int SSLSocket::read(void* aBuffer, int aBufLen) {
	if(!ssl) {
		return -1;
	}
	const int result = SSL_read(ssl, aBuffer, aBufLen);
	// Only an authenticated TLS close_notify terminates a close-delimited HTTP
	// body successfully. A bare TCP EOF must still fail as a truncated TLS stream.
	if(http && result == 0 && SSL_get_error(ssl, result) == SSL_ERROR_ZERO_RETURN)
		return 0;
	int len = checkSSL(result);

	if(len > 0) {
		stats.totalDown += len;
		//dcdebug("In(s): %.*s\n", len, (char*)aBuffer);
	}
	return len;
}

int SSLSocket::write(const void* aBuffer, int aLen) {
	if(!ssl) {
		return -1;
	}
	int ret = checkSSL(SSL_write(ssl, aBuffer, aLen));
	if(ret > 0) {
		stats.totalUp += ret;
		//dcdebug("Out(s): %.*s\n", ret, (char*)aBuffer);
	}
	return ret;
}

int SSLSocket::checkSSL(int ret) {
	if(!ssl) {
		return -1;
	}
	if(ret <= 0) {
		/* inspired by boost.asio (asio/ssl/detail/impl/engine.ipp, function engine::perform) and
		the SSL_get_error doc at <https://www.openssl.org/docs/ssl/SSL_get_error.html>. */
		auto err = SSL_get_error(ssl, ret);
		switch(err) {
		case SSL_ERROR_NONE:		// Fallthrough - YaSSL doesn't for example return an openssl compatible error on recv fail
		case SSL_ERROR_WANT_READ:	// Fallthrough
		case SSL_ERROR_WANT_WRITE:
			return -1;
		case SSL_ERROR_ZERO_RETURN:
			throw SocketException(_("Connection closed"));
		case SSL_ERROR_SYSCALL:
			{
				auto sys_err = ERR_get_error();
				if(sys_err == 0) {
					if(ret == 0) {
						dcdebug("TLS error: call ret = %d, SSL_get_error = %d, ERR_get_error = %lu\n", ret, err, sys_err);
						throw SSLSocketException(_("Connection closed"));
					}
					sys_err = getLastError();
				}
				// Leave nothing behind for the next TLS call on this thread to misread.
				ERR_clear_error();

				if (sys_err != 0) {
					throw SSLSocketException(sys_err);
				} else {
					// For compatibility, see the BUGS section at https://www.openssl.org/docs/man1.1.1/man3/SSL_get_error.html
					// @todo remove when drop support of the 1.1.1 branch 
					throw SSLSocketException(_("Connection closed"));
				}
			}
		default:
			/* Check for a few more errors like unclean TLS connection closures and keyprint mismatch first.
			If the error is none of these then display the error string provided by the lib - 
			not localized but still much more informative than a vague default. */
			auto sys_err = ERR_get_error();
			string errorMsg;

#if OPENSSL_VERSION_NUMBER >= 0x30000000L
			if (err == SSL_ERROR_SSL && ERR_GET_REASON(sys_err) == SSL_R_UNEXPECTED_EOF_WHILE_READING) {
				errorMsg = _("Connection closed");
			} else
#endif
			{
				int v_err = SSL_get_verify_result(ssl);
				if (v_err == X509_V_ERR_APPLICATION_VERIFICATION) {
					errorMsg = _("Keyprint mismatch");
				} else if (v_err != X509_V_OK) {
					errorMsg = X509_verify_cert_error_string(v_err);
				} else {
					// ERR_error_string with no buffer writes to a static one shared by every thread.
					char buf[256];
					ERR_error_string_n(sys_err, buf, sizeof(buf));
					errorMsg = buf;
				}
			}

			dcdebug("TLS error: call ret = %d, SSL_get_error = %d, ERR_get_error = %lu, error string: %s\n", ret, err, sys_err,
				errorMsg.c_str());
			// Leave nothing behind for the next TLS call on this thread to misread.
			ERR_clear_error();
			throw SSLSocketException(str(F_("TLS error : %1%") % errorMsg));
		}
	}
	return ret;
}

std::pair<bool, bool> SSLSocket::wait(uint32_t millis, bool checkRead, bool checkWrite) {
	if(checkRead && hasPendingRead()) {
		return std::make_pair(true, false);
	}
	return Socket::wait(millis, checkRead, checkWrite);
}

SocketWaitResult SSLSocket::wait(uint32_t millis, bool checkRead, bool checkWrite, const SocketWakeup& wakeup) {
	if(checkRead && hasPendingRead()) {
		return { true, false, false };
	}
	return Socket::wait(millis, checkRead, checkWrite, wakeup);
}

bool SSLSocket::hasPendingRead() {
	if(!ssl) {
		return false;
	}

	/** @todo Take writing into account as well if reading is possible? */
	char c;
	return SSL_peek(ssl, &c, 1) > 0;
}

bool SSLSocket::isTrusted() const noexcept {
	if(!ssl) {
		return false;
	}

	if(SSL_get_verify_result(ssl) != X509_V_OK) {
		return false;
	}

	X509* cert = SSL_get_peer_certificate(ssl);
	if(!cert) {
		return false;
	}

	X509_free(cert);

	return true;
}

bool SSLSocket::getExpiredCertificate(time_t& notAfter) const noexcept {
	// An expired certificate only gets this far when its keyprint was pinned (CryptoManager::verify_callback), or
	// untrusted peers are allowed; either way the verification result keeps the error.
	if(!ssl || SSL_get_verify_result(ssl) != X509_V_ERR_CERT_HAS_EXPIRED) {
		return false;
	}

	X509* cert = SSL_get_peer_certificate(ssl);
	if(!cert) {
		return false;
	}

	tm expiry {};
	const auto* end = X509_get0_notAfter(cert);
	const bool parsed = end && ASN1_TIME_to_tm(end, &expiry) == 1;
	X509_free(cert);
	if(!parsed) {
		return false;
	}

#ifdef _WIN32
	const auto time = _mkgmtime(&expiry);
#else
	const auto time = timegm(&expiry);
#endif
	if(time == static_cast<time_t>(-1)) {
		return false;
	}
	notAfter = time;
	return true;
}

std::string SSLSocket::getCipherName() const noexcept {
	if(!ssl)
		return Util::emptyString;

	return SSL_get_cipher_name(ssl);
}

std::string SSLSocket::getKeyExchangeGroup() const noexcept {
	if(!ssl || !SSL_is_init_finished(ssl))
		return Util::emptyString;
#if OPENSSL_VERSION_NUMBER >= 0x30200000L
	// The function only reads, but is declared to take a non-const SSL.
	const char* name = SSL_get0_group_name(const_cast<::SSL*>(static_cast<const ::SSL*>(ssl)));
	return name ? name : Util::emptyString;
#else
	return Util::emptyString;
#endif
}

bool SSLSocket::isPostQuantum() const noexcept {
	return ssl && SSL_version(ssl) >= TLS1_3_VERSION && CryptoManager::isPostQuantumGroup(getKeyExchangeGroup());
}

std::string SSLSocket::getTlsInfo() const noexcept {
	if(!ssl || !SSL_is_init_finished(ssl))
		return Util::emptyString;

	string info = SSL_get_version(ssl);
	info += ", ";
	info += SSL_get_cipher_name(ssl);
	const auto group = getKeyExchangeGroup();
	if(!group.empty()) {
		info += ", " + group;
		if(isPostQuantum())
			info += string(" (") + _("post-quantum") + ")";
	}
	return info;
}

ByteVector SSLSocket::getKeyprint() const noexcept {
	if(!ssl)
		return ByteVector();
	X509* x509 = SSL_get_peer_certificate(ssl);

	if(!x509)
		return ByteVector();

	ByteVector res = ssl::X509_digest(x509, EVP_sha256());

	X509_free(x509);
	return res;
}

bool SSLSocket::verifyKeyprint(const string& expKP, bool allowUntrusted) noexcept {
	if(!ssl)
		return true;

	if(expKP.empty() || expKP.find("/") == string::npos)
		return allowUntrusted; 

	verifyData.reset(new CryptoManager::SSLVerifyData(allowUntrusted, expKP));
	SSL_set_ex_data(ssl, CryptoManager::idxVerifyData, verifyData.get());

	X509_STORE* store = X509_STORE_new();

	bool result = false;
	int err = SSL_get_verify_result(ssl);
	if(store) {
		X509_STORE_CTX* vrfy_ctx = X509_STORE_CTX_new();
		X509* cert = SSL_get_peer_certificate(ssl);

		if(vrfy_ctx && cert && X509_STORE_CTX_init(vrfy_ctx, store, cert, SSL_get_peer_cert_chain(ssl))) {
			X509_STORE_CTX_set_ex_data(vrfy_ctx, SSL_get_ex_data_X509_STORE_CTX_idx(), ssl);
			X509_STORE_CTX_set_verify_cb(vrfy_ctx, SSL_get_verify_callback(ssl));

			int verify_result = 0;
			if((verify_result = X509_verify_cert(vrfy_ctx)) >= 0) {
				err = X509_STORE_CTX_get_error(vrfy_ctx);

				// Watch out for weird library errors that might not set the context error code
				if(err == X509_V_OK && verify_result == 0)
					err = X509_V_ERR_UNSPECIFIED;

				// This is for people who don't restart their clients and have low expiration time on their cert
				result = (err == X509_V_OK || err == X509_V_ERR_CERT_HAS_EXPIRED) || (allowUntrusted && err != X509_V_ERR_APPLICATION_VERIFICATION);
			}
		}

		if(cert) X509_free(cert);
		if(vrfy_ctx) X509_STORE_CTX_free(vrfy_ctx);
		if(store) X509_STORE_free(store);
	}

	// KeyPrint is a strong indicator of trust
	SSL_set_verify_result(ssl, err);

	return result;
}

void SSLSocket::shutdown() noexcept {
	if(ssl)
		SSL_shutdown(ssl);
}

void SSLSocket::close() noexcept {
	if(ssl) {
		ssl.reset();
	}
	Socket::shutdown();
	Socket::close();
}

} // namespace dcpp
