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

#ifndef DCPLUSPLUS_DCPP_CRYPTO_MANAGER_H
#define DCPLUSPLUS_DCPP_CRYPTO_MANAGER_H

#include <dcpp/core/header/typedefs.h>

#include <dcpp/settings/SettingsManager.h>

#include <dcpp/core/classes/Exception.h>
#include <dcpp/core/Singleton.h>

#include <dcpp/core/crypto/SSL.h>

namespace dcpp {

using std::pair;
using std::string;

STANDARD_EXCEPTION(CryptoException);

class CryptoManager : public Singleton<CryptoManager>
{
public:
	typedef pair<bool, string> SSLVerifyData;

	enum SSLContext {
		SSL_CLIENT,
		SSL_SERVER,
		SSL_HTTP
	};

	string makeKey(const string& aLock);
	const string& getLock() { return lock; }
	const string& getPk() { return pk; }
	bool isExtended(const string& aLock) { return strncmp(aLock.c_str(), "EXTENDEDPROTOCOL", 16) == 0; }

	void decodeBZ2(const uint8_t* is, size_t sz, string& os);

	string encryptSUDP(const uint8_t* aKey, const string& aCmd);
	bool decryptSUDP(const uint8_t* aKey, const uint8_t* aData, size_t aDataLen, string& result_);

	SSL_CTX* getSSLContext(SSLContext wanted);
	static SSL_CTX* getHttpContext();
#ifdef _WIN32
	/** Verify a server chain for host with the Windows chain engine, which can fetch
	missing roots and intermediates. Returns X509_V_OK or an X509_V_ERR_* code. */
	static int verifySystemChain(X509* leaf, STACK_OF(X509)* untrusted, const string& host);
	/** HTTPS verification: OpenSSL's store first, then Windows for a missing issuer. */
	static int verifyHttpChain(X509_STORE_CTX* ctx, void*);
#endif

	void loadCertificates() noexcept;
	void generateCertificate();
	bool checkCertificate(int minValidityDays = 0) noexcept;
	const ByteVector& getKeyprint() const noexcept;

	bool TLSOk() const noexcept;

	static void locking_function(int mode, int n, const char* /*file*/, int /*line*/);
	static int verify_callback(int preverify_ok, X509_STORE_CTX *ctx);

	static string keyprintToString(const ByteVector& kp) noexcept;

	/**
	 * TLS 1.3 key exchange groups in order of preference, for OpenSSL's group list syntax: the hybrid of
	 * X25519 and ML-KEM-768 first, so a recording of the traffic stays unreadable to a future quantum
	 * computer, then classical groups for peers without it. A group a build of OpenSSL doesn't have is
	 * skipped (the "?"), and the groups marked "*" get a key share in the first message, so a peer that
	 * only knows X25519 doesn't cost an extra round trip. This is OpenSSL 3.5's own default list, written
	 * out so the choice doesn't change with the library, and with the P-256 hybrid added.
	 * @param classicalOnly leave out the post-quantum hybrids (see avoidPostQuantumFor)
	 */
	static const char* keyExchangeGroups(bool classicalOnly) noexcept;

	/** Whether a negotiated key exchange group (such as "X25519MLKEM768") includes a post-quantum KEM. */
	static bool isPostQuantumGroup(const string& groupName) noexcept;

	/** How long a peer that failed the handshake with the post-quantum key exchange is offered only classical groups, in milliseconds. */
	static const uint64_t PQ_AVOID_TIME = 60 * 60 * 1000;

	/**
	 * Remember that connecting to @a ip failed before it answered the first handshake message. The
	 * post-quantum key exchange makes that message about 1.5 KB, which a few old middleboxes and servers
	 * can't handle; the next connections to that address within PQ_AVOID_TIME offer only classical groups.
	 */
	static void avoidPostQuantumFor(const string& ip, uint64_t aTick);
	static bool avoidsPostQuantum(const string& ip, uint64_t aTick);
	/** Forget every such address; for tests. */
	static void forgetPostQuantumAvoided();

	static int idxVerifyData;

private:

	friend class Singleton<CryptoManager>;

	CryptoManager();
	virtual ~CryptoManager();

	ssl::SSL_CTX clientContext;
	ssl::SSL_CTX serverContext;

	void sslRandCheck();

	bool certsLoaded;

	static CriticalSection* cs;
	static char idxVerifyDataName[];
	static SSLVerifyData trustedKeyprint;
	static SSLVerifyData trustedExpiredKeyprint;

	ByteVector keyprint;
	const string lock;
	const string pk;

	string keySubst(const uint8_t* aKey, size_t len, size_t n);
	bool isExtra(uint8_t b) {
		return (b == 0 || b==5 || b==124 || b==96 || b==126 || b==36);
	}

	static string formatError(X509_STORE_CTX *ctx, const string& message);
	static string getNameEntryByNID(X509_NAME* name, int nid) noexcept;

	void loadKeyprint(const string& file) noexcept;
};

} // namespace dcpp

#endif // !defined(CRYPTO_MANAGER_H)
