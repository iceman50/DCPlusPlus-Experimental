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

#ifndef DCPLUSPLUS_DCPP_WEB_TLS_H
#define DCPLUSPLUS_DCPP_WEB_TLS_H

#include <dcpp/core/classes/Exception.h>
#include <dcpp/core/crypto/SSL.h>

#include <memory>
#include <string>

namespace dcpp {
namespace web {

using std::string;

STANDARD_EXCEPTION(WebTlsException);

/**
 * The TLS identity of the built-in web server. It is deliberately separate from the certificate
 * the client uses towards hubs and peers, so that the web port can't be linked to the client's
 * CID or keyprint, and so that it asks browsers for no client certificate.
 *
 * Without a configured certificate it makes, keeps and reuses a self-signed one (an EC P-256 key,
 * valid for a year, renewed a month before it expires). Browsers warn about a self-signed
 * certificate; a user who wants that gone points the server at their own certificate and key.
 */
class WebTlsContext {
public:
	/**
	 * @param certPath a PEM file with the certificate and any intermediates, or empty
	 * @param keyPath a PEM file with the private key (not encrypted), or empty
	 * @param generatedDir where the self-signed pair is kept when both paths are empty
	 * @throws WebTlsException when a configured file can't be used; it never falls back to a
	 *         generated certificate in that case, so a mistyped path is not hidden
	 */
	static std::unique_ptr<WebTlsContext> create(const string& certPath, const string& keyPath, const string& generatedDir);

	::SSL_CTX* get() noexcept { return static_cast< ::SSL_CTX*>(context); }

	/** SHA-256 of the certificate, as upper-case hex pairs separated by colons. */
	const string& fingerprint() const noexcept { return fingerprintText; }
	/** True when the certificate is the one made by this client. */
	bool isGenerated() const noexcept { return generated; }
	const string& getCertPath() const noexcept { return usedCertPath; }

	/** Make a self-signed certificate and key and write them as PEM files. Throws WebTlsException. */
	static void generate(const string& certPath, const string& keyPath);

	/** The days left on a PEM certificate file; negative when it has expired, -100000 when it can't be read. */
	static int daysLeft(const string& certPath);

	/** Whether the private key file matches the certificate file. */
	static bool keyMatches(const string& certPath, const string& keyPath);

private:
	WebTlsContext() : context(nullptr) { }

	ssl::SSL_CTX context;
	string fingerprintText;
	string usedCertPath;
	bool generated = false;
};

}
}

#endif
