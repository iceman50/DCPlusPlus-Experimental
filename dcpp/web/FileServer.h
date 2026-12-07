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

#ifndef DCPLUSPLUS_DCPP_WEB_FILE_SERVER_H
#define DCPLUSPLUS_DCPP_WEB_FILE_SERVER_H

#include <dcpp/web/server/HttpMessage.h>

#include <mutex>
#include <string>

namespace dcpp {
namespace web {

/**
 * Serves the web UI's files from one folder, and nothing outside it: a path that could leave the
 * folder (dot segments, drive letters, stream names, device names) is refused before the disk is
 * touched. A page request (Accept: text/html) for a path that has no file gets the UI's index page,
 * because the UI draws its own routes.
 */
class FileServer {
public:
	/** The largest file served, since it is read into memory. */
	static constexpr int64_t maxFileSize = 64 * 1024 * 1024;

	void setResourcePath(const std::string& path);
	std::string getResourcePath() const;

	/** Answer a GET or HEAD request for a path outside /api. */
	HttpResponse handle(const HttpRequest& request) const;

	static const char* mimeType(const std::string& fileName) noexcept;

	/**
	 * Answer a GET or HEAD request with the content of a file anywhere on disk (the caller has decided it may
	 * be read). The type comes from the name, except that what a browser would run (HTML, scripts, SVG, XML)
	 * is sent as plain text, since the files come from other users and this server's pages must not run them.
	 */
	HttpResponse serveLocalFile(const HttpRequest& request, const std::string& path, const std::string& name) const;

	/** A path piece that Windows treats as a device (CON, NUL, COM1...) or that ends in a dot or space. */
	static bool isReservedName(const std::string& segment) noexcept;

private:
	HttpResponse serveFile(const HttpRequest& request, const std::string& root, const std::string& relative, bool noCache) const;
	static HttpResponse serveFromPath(const HttpRequest& request, const std::string& path, const std::string& name, const char* cacheControl, bool inert);

	mutable std::mutex mutex;
	std::string resourcePath;
};

}
}

#endif
