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

#ifndef DCPLUSPLUS_DCPP_SSLSOCKET_H
#define DCPLUSPLUS_DCPP_SSLSOCKET_H

#include <dcpp/core/header/typedefs.h>

#include <dcpp/core/crypto/CryptoManager.h>
#include <dcpp/connection/socket/Socket.h>
#include <dcpp/core/Singleton.h>

#include <dcpp/core/crypto/SSL.h>

namespace dcpp {

using std::unique_ptr;
using std::string;

class SSLSocketException : public SocketException 
{
public:
#ifdef _DEBUG
	SSLSocketException(const string& aError) noexcept : SocketException("SSLSocketException: " + aError) { }
#else //_DEBUG
	SSLSocketException(const string& aError) noexcept : SocketException(aError) { }
#endif // _DEBUG
	SSLSocketException(int aError) noexcept : SocketException(aError) { }

	virtual ~SSLSocketException() throw() { }
};

class SSLSocket : public Socket 
{
public:
	SSLSocket(CryptoManager::SSLContext context, bool allowUntrusted, const string& expKP, const string& hostName_);
	/** HTTP uses system trust and hostname verification; other contexts are unverified. */
	SSLSocket(CryptoManager::SSLContext context, const string& hostName_);
	/** The accepting side only, with a context the caller owns and keeps alive for as long as the socket exists:
	the built-in web server's certificate, which must not be the hub identity. No client certificate is asked for. */
	explicit SSLSocket(SSL_CTX* serverContext);

	virtual ~SSLSocket() { verifyData.reset(); }

	virtual uint16_t accept(const Socket& listeningSocket);
	virtual void connect(const string& aIp, const string& aPort);
	virtual int read(void* aBuffer, int aBufLen);
	virtual int write(const void* aBuffer, int aLen);
	virtual std::pair<bool, bool> wait(uint32_t millis, bool checkRead, bool checkWrite);
	virtual SocketWaitResult wait(uint32_t millis, bool checkRead, bool checkWrite, const SocketWakeup& wakeup);
	virtual void shutdown() noexcept;
	virtual void close() noexcept;

	virtual bool isSecure() const noexcept { return true; }

	bool isPrivateTransferSecure() const noexcept override;
	virtual bool isTrusted() const noexcept;
	bool getExpiredCertificate(time_t& notAfter) const noexcept override;
	bool isKeyprintMismatch() const noexcept override { return keyprintMismatch; }
	virtual string getCipherName() const noexcept;
	string getTlsInfo() const noexcept override;
	bool isPostQuantum() const noexcept override;
	virtual ByteVector getKeyprint() const noexcept;
	virtual bool verifyKeyprint(const string& expKeyp, bool allowUntrusted) noexcept;

	virtual bool waitConnected(uint32_t millis);
	virtual bool waitAccepted(uint32_t millis);
	/** Additional Windows revocation check for HTTPS callers requiring it. */
	void verifyHttpRevocation();

#ifdef _DEBUG
	/** True once the underlying TCP connection has completed and TLS setup has begun. */
	bool hasTLSState() const noexcept { return ssl != nullptr; }
#endif

protected:
	/** A client handshake that has not got a first answer from the peer: see CryptoManager::avoidPostQuantumFor. */
	void noteFailedFirstAnswer(bool timedOut) noexcept;

private:
	bool hasPendingRead();
	/** The negotiated key exchange group, such as "X25519MLKEM768"; empty when there is none (TLS 1.2 with an RSA key exchange) or it can't be told. */
	string getKeyExchangeGroup() const noexcept;

	SSL_CTX* ctx;
	ssl::SSL ssl;

	unique_ptr<CryptoManager::SSLVerifyData> verifyData;	// application data used by CryptoManager::verify_callback(...)

	int checkSSL(int ret);
	bool waitWant(int ret, uint32_t millis);
	string hostName;
	bool http = false;
	bool classicalOnly = false;		// client: only classical key exchange groups were offered
	bool avoidanceNoted = false;
	uint64_t handshakeStart = 0;
	bool keyprintMismatch = false;	// kept after the connection is closed
};

} // namespace dcpp

#endif // SSLSOCKET_H
