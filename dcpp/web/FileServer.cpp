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
#include <dcpp/web/FileServer.h>

#include <dcpp/core/io/File.h>
#include <dcpp/web/api/Json.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace dcpp {
namespace web {

namespace {

struct Mime { const char* ext; const char* type; };
const Mime mimes[] = {
	{ "html", "text/html; charset=utf-8" },
	{ "htm", "text/html; charset=utf-8" },
	{ "js", "application/javascript; charset=utf-8" },
	{ "mjs", "application/javascript; charset=utf-8" },
	{ "css", "text/css; charset=utf-8" },
	{ "json", "application/json" },
	{ "map", "application/json" },
	{ "webmanifest", "application/manifest+json" },
	{ "txt", "text/plain; charset=utf-8" },
	{ "xml", "text/xml" },
	{ "svg", "image/svg+xml" },
	{ "png", "image/png" },
	{ "jpg", "image/jpeg" },
	{ "jpeg", "image/jpeg" },
	{ "gif", "image/gif" },
	{ "bmp", "image/bmp" },
	{ "ico", "image/vnd.microsoft.icon" },
	{ "webp", "image/webp" },
	{ "tif", "image/tiff" },
	{ "tiff", "image/tiff" },
	{ "woff", "font/woff" },
	{ "woff2", "font/woff2" },
	{ "ttf", "application/x-font-ttf" },
	{ "wasm", "application/wasm" },
	{ "pdf", "application/pdf" },
	{ "zip", "application/zip" },
	{ "mp3", "audio/mpeg" },
	{ "flac", "audio/x-flac" },
	{ "m4a", "audio/mp4" },
	{ "ogg", "audio/ogg" },
	{ "wav", "audio/vnd.wave" },
	{ "mp4", "video/mp4" },
	{ "webm", "video/webm" },
	{ "mkv", "video/x-matroska" },
	{ "avi", "video/avi" },
	{ "mov", "video/quicktime" },
	{ "mpg", "video/mpeg" },
	{ "mpeg", "video/mpeg" },
	{ nullptr, nullptr }
};

std::string lower(std::string s) {
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

// "bytes=a-b", "bytes=a-" or "bytes=-n" (one range); false for anything else, which is then served whole.
bool parseRange(const std::string& header, int64_t size, int64_t& start, int64_t& end) {
	if(header.compare(0, 6, "bytes=") != 0 || size <= 0) {
		return false;
	}

	const auto spec = header.substr(6);
	const auto dash = spec.find('-');
	if(dash == std::string::npos || spec.find(',') != std::string::npos) {
		return false;
	}

	const auto first = spec.substr(0, dash);
	const auto last = spec.substr(dash + 1);
	const auto digits = [](const std::string& s) {
		return !s.empty() && s.size() < 19 && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
	};

	if(first.empty()) {
		if(!digits(last)) {
			return false;
		}
		const auto n = std::stoll(last);
		if(n == 0) {
			return false;
		}
		start = std::max<int64_t>(0, size - n);
		end = size - 1;
		return true;
	}

	if(!digits(first) || (!last.empty() && !digits(last))) {
		return false;
	}

	start = std::stoll(first);
	end = last.empty() ? size - 1 : std::min<int64_t>(std::stoll(last), size - 1);
	return start <= end && start < size;
}

HttpResponse textResponse(int status, const std::string& text) {
	HttpResponse r;
	r.status = status;
	r.addHeader("Content-Type", "text/plain; charset=utf-8");
	r.addHeader("Cache-Control", "no-store");
	r.body = text;
	return r;
}

}

const char* FileServer::mimeType(const std::string& fileName) noexcept {
	const auto dot = fileName.rfind('.');
	if(dot == std::string::npos) {
		return nullptr;
	}

	const auto ext = lower(fileName.substr(dot + 1));
	for(int i = 0; mimes[i].ext; ++i) {
		if(ext == mimes[i].ext) {
			return mimes[i].type;
		}
	}
	return nullptr;
}

bool FileServer::isReservedName(const std::string& segment) noexcept {
	if(segment.empty()) {
		return true;
	}

	// Windows ignores trailing dots and spaces, so "index.html." opens "index.html" and "con " opens a device.
	if(segment.back() == '.' || segment.back() == ' ') {
		return true;
	}

	auto stem = lower(segment.substr(0, segment.find('.')));
	while(!stem.empty() && stem.back() == ' ') {
		stem.pop_back();
	}

	if(stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" || stem == "conin$" || stem == "conout$") {
		return true;
	}
	if(stem.size() == 4 && (stem.compare(0, 3, "com") == 0 || stem.compare(0, 3, "lpt") == 0) && stem[3] >= '0' && stem[3] <= '9') {
		return true;
	}
	return false;
}

void FileServer::setResourcePath(const std::string& path) {
	std::lock_guard<std::mutex> l(mutex);
	resourcePath = path;
	if(!resourcePath.empty() && resourcePath.back() != PATH_SEPARATOR && resourcePath.back() != '/') {
		resourcePath += PATH_SEPARATOR;
	}
}

std::string FileServer::getResourcePath() const {
	std::lock_guard<std::mutex> l(mutex);
	return resourcePath;
}

HttpResponse FileServer::handle(const HttpRequest& request) const {
	if(request.method != "GET" && request.method != "HEAD") {
		auto r = textResponse(405, "Method not allowed");
		r.addHeader("Allow", "GET, HEAD");
		return r;
	}

	const auto root = getResourcePath();
	if(root.empty() || !File::isDirectory(root)) {
		return textResponse(404, "The web UI is not installed: its files (the web-resources folder) were not found");
	}

	std::string decoded;
	if(!percentDecode(request.path, decoded, false) || decoded.empty() || decoded[0] != '/') {
		return textResponse(400, "Invalid path");
	}

	std::string relative = decoded.substr(1);
	if(relative.empty() || relative.back() == '/') {
		relative += "index.html";
	}

	if(!isSafeRelativePath(relative)) {
		return textResponse(400, "Invalid path");
	}

	size_t pos = 0;
	while(pos <= relative.size()) {
		auto end = relative.find('/', pos);
		if(end == std::string::npos) {
			end = relative.size();
		}
		if(isReservedName(relative.substr(pos, end - pos))) {
			return textResponse(400, "Invalid path");
		}
		pos = end + 1;
	}

	std::string native = relative;
	std::replace(native.begin(), native.end(), '/', PATH_SEPARATOR);

	const auto full = root + native;
	if(File::getSize(full) >= 0 && !File::isDirectory(full)) {
		return serveFile(request, root, relative, relative == "index.html");
	}

	// The UI draws its own routes: a page request for a path with no file gets the index page.
	if(request.header("Accept").find("text/html") != std::string::npos && File::getSize(root + "index.html") >= 0) {
		return serveFile(request, root, "index.html", true);
	}

	return textResponse(404, "File not found");
}

HttpResponse FileServer::serveFile(const HttpRequest& request, const std::string& root, const std::string& relative, bool noCache) const {
	std::string native = relative;
	std::replace(native.begin(), native.end(), '/', PATH_SEPARATOR);
	// The UI's files keep their names over updates, so a browser must ask for them again each time.
	return serveFromPath(request, root + native, relative, noCache ? "no-store" : "no-cache", false);
}

HttpResponse FileServer::serveLocalFile(const HttpRequest& request, const std::string& path, const std::string& name) const {
	// The content of a hash never changes, but it may be private to the user.
	return serveFromPath(request, path, name, "private, max-age=86400", true);
}

HttpResponse FileServer::serveFromPath(const HttpRequest& request, const std::string& path, const std::string& name, const char* cacheControl, bool inert) {
	std::string data;
	try {
		File f(path, File::READ, File::OPEN);
		const auto size = f.getSize();
		if(size < 0 || size > maxFileSize) {
			return textResponse(413, "The file is too large");
		}

		data.resize(static_cast<size_t>(size));
		size_t done = 0;
		while(done < data.size()) {
			size_t n = data.size() - done;
			if(f.read(&data[done], n) == 0 || n == 0) {
				break;
			}
			done += n;
		}
		data.resize(done);
	} catch(const std::exception&) {
		return textResponse(404, "File not found");
	}

	HttpResponse r;
	const auto* type = mimeType(name);
	if(inert && type) {
		const std::string t(type);
		if(t.compare(0, 9, "text/html") == 0 || t.compare(0, 8, "text/xml") == 0 || t.find("javascript") != std::string::npos ||
			t.find("svg") != std::string::npos || t.find("manifest") != std::string::npos || t.find("wasm") != std::string::npos)
		{
			type = "text/plain; charset=utf-8";
		}
	}
	r.addHeader("Content-Type", type ? type : "application/octet-stream");
	r.addHeader("Cache-Control", cacheControl);
	r.addHeader("Accept-Ranges", "bytes");

	int64_t start = 0, end = 0;
	if(parseRange(request.header("Range"), static_cast<int64_t>(data.size()), start, end)) {
		r.status = 206;
		r.addHeader("Content-Range", "bytes " + std::to_string(start) + "-" + std::to_string(end) + "/" + std::to_string(data.size()));
		r.body = data.substr(static_cast<size_t>(start), static_cast<size_t>(end - start + 1));
	} else {
		r.body = std::move(data);
	}
	return r;
}

}
}
