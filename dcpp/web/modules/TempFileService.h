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

#ifndef DCPLUSPLUS_DCPP_WEB_TEMP_FILE_SERVICE_H
#define DCPLUSPLUS_DCPP_WEB_TEMP_FILE_SERVICE_H

#include <cstddef>
#include <deque>
#include <mutex>
#include <string>

namespace dcpp {
namespace web {

/**
 * The files a client uploads to POST /temp, to be shared with "share/temp_shares". Each is kept in a folder of
 * its own (so it keeps the name it was uploaded with) below the web server's temp folder, which is emptied
 * when the server starts and stops.
 */
class TempFileService {
public:
	/** The largest upload (it is read into memory first). */
	static constexpr size_t maxFileSize = 128 * 1024 * 1024;
	/** How many uploads are kept; the oldest go first. */
	static constexpr size_t maxFiles = 50;

	TempFileService() = default;
	~TempFileService();

	TempFileService(const TempFileService&) = delete;
	TempFileService& operator=(const TempFileService&) = delete;

	/** Empty the temp folder of what an earlier run left. */
	void start();
	/** Remove the uploads. */
	void stop();

	/**
	 * Keep a file.
	 * @param name the name it was uploaded with (anything that isn't a file name is replaced)
	 * @return the id of the file
	 * @throws Exception when it can't be written
	 */
	std::string add(const std::string& name, const std::string& content);

	/** The path of an upload; empty when there is none with the id (any more). */
	std::string getPath(const std::string& id) const;

	/** The folder of the uploads. */
	static std::string getFolder();

private:
	struct Item {
		std::string id;
		std::string path;
		std::string folder;
	};

	static void removeItem(const Item& item) noexcept;

	mutable std::mutex mutex;
	std::deque<Item> items;
	bool running = false;
};

}
}

#endif
