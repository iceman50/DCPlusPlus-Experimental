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

#ifndef DCPLUSPLUS_DCPP_WEB_FILE_TYPE_UTILS_H
#define DCPLUSPLUS_DCPP_WEB_FILE_TYPE_UTILS_H

#include <dcpp/web/api/Json.h>

#include <cstdint>
#include <string>

namespace dcpp {
namespace web {

/** How files and folders are described to the web interface (shared by the file lists, share, queue and transfers). */
struct FileTypeUtils {
	/** The extension without the dot, in lower case ("" for a file without one). */
	static std::string getExtension(const std::string& name);
	/** "audio", "compressed", "document", "executable", "picture", "video", or "other" */
	static std::string getContentType(const std::string& extension);

	/** { id: "file", content_type, str } */
	static json serializeFileType(const std::string& name);
	/** { id: "directory", str, files?, directories? }; pass -1 for counts that aren't known. */
	static json serializeFolderType(int64_t files = -1, int64_t directories = -1);
	/** "3 files, 2 folders", the way the web interface shows folder content. */
	static std::string formatFolderContent(int64_t files, int64_t directories);
};

}
}

#endif
