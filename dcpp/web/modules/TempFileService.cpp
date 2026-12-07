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
#include <dcpp/web/modules/TempFileService.h>

#include <dcpp/core/classes/Exception.h>
#include <dcpp/core/crypto/SecureRandom.h>
#include <dcpp/core/io/File.h>
#include <dcpp/util/Util.h>

#include <filesystem>

namespace dcpp {
namespace web {

namespace {

std::filesystem::path toPath(const std::string& utf8) {
	return std::filesystem::u8path(utf8);
}

std::string randomId() {
	char buf[16];
	SecureRandom::fill(buf, sizeof(buf));

	static const char digits[] = "0123456789abcdef";
	std::string ret;
	for(unsigned char c: buf) {
		ret += digits[c >> 4];
		ret += digits[c & 15];
	}
	return ret;
}

}

TempFileService::~TempFileService() {
	stop();
}

std::string TempFileService::getFolder() {
	return Util::getPath(Util::PATH_USER_LOCAL) + "WebTemp" + PATH_SEPARATOR_STR;
}

void TempFileService::start() {
	std::error_code ec;
	std::filesystem::remove_all(toPath(getFolder()), ec);

	std::lock_guard<std::mutex> l(mutex);
	running = true;
}

void TempFileService::stop() {
	std::deque<Item> old;
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!running) {
			return;
		}
		running = false;
		old.swap(items);
	}

	for(const auto& item: old) {
		removeItem(item);
	}

	std::error_code ec;
	std::filesystem::remove(toPath(getFolder()), ec);
}

void TempFileService::removeItem(const Item& item) noexcept {
	std::error_code ec;
	std::filesystem::remove_all(toPath(item.folder), ec);
}

std::string TempFileService::add(const std::string& name, const std::string& content) {
	if(content.size() > maxFileSize) {
		throw Exception("The file is too large");
	}

	// What isn't a file name (a path, a device) becomes one; a name that is nothing is "file".
	auto fileName = Util::validateFileName(Util::getFileName(name, '/'));
	fileName = Util::getFileName(fileName, '\\');
	while(!fileName.empty() && (fileName.back() == '.' || fileName.back() == ' ')) {
		fileName.pop_back();
	}
	if(fileName.empty()) {
		fileName = "file";
	}

	Item item;
	item.id = randomId();
	item.folder = getFolder() + item.id + PATH_SEPARATOR_STR;
	item.path = item.folder + fileName;

	{
		std::lock_guard<std::mutex> l(mutex);
		if(!running) {
			throw Exception("The web server is not running");
		}
	}

	std::error_code ec;
	std::filesystem::create_directories(toPath(item.folder), ec);
	if(ec) {
		throw Exception("Failed to create the folder of the file: " + ec.message());
	}

	try {
		File file(item.path, File::WRITE, File::TRUNCATE | File::CREATE);
		file.write(content);
	} catch(const FileException& e) {
		removeItem(item);
		throw Exception("Failed to write the file: " + e.getError());
	}

	std::deque<Item> evicted;
	bool stopped = false;
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!running) {
			stopped = true;
		} else {
			items.push_back(item);
			while(items.size() > maxFiles) {
				evicted.push_back(std::move(items.front()));
				items.pop_front();
			}
		}
	}

	for(const auto& old: evicted) {
		removeItem(old);
	}
	if(stopped) {
		// The server stopped while the file was written.
		removeItem(item);
		throw Exception("The web server is not running");
	}
	return item.id;
}

std::string TempFileService::getPath(const std::string& id) const {
	std::lock_guard<std::mutex> l(mutex);
	for(const auto& item: items) {
		if(item.id == id) {
			return item.path;
		}
	}
	return std::string();
}

}
}
