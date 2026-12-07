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
#include <dcpp/web/modules/FileTypeUtils.h>

#include <dcpp/hub/AdcHub.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>

#include <algorithm>

namespace dcpp {
namespace web {

std::string FileTypeUtils::getExtension(const std::string& name) {
	const auto dot = name.rfind('.');
	if(dot == std::string::npos || dot + 1 >= name.size() || name.find_first_of("/\\", dot) != std::string::npos) {
		return std::string();
	}
	return Text::toLower(name.substr(dot + 1));
}

std::string FileTypeUtils::getContentType(const std::string& extension) {
	static const char* const names[] = { "audio", "compressed", "document", "executable", "picture", "video" };
	// The lists are sorted; the first call fills them in, so it has to be made once before threads use it.
	static const auto& lists = AdcHub::getSearchExts();

	for(size_t i = 0; i < lists.size() && i < sizeof(names) / sizeof(names[0]); ++i) {
		if(std::binary_search(lists[i].begin(), lists[i].end(), extension)) {
			return names[i];
		}
	}
	return "other";
}

json FileTypeUtils::serializeFileType(const std::string& name) {
	const auto ext = getExtension(name);
	return {
		{ "id", "file" },
		{ "content_type", getContentType(ext) },
		{ "str", ext }
	};
}

std::string FileTypeUtils::formatFolderContent(int64_t files, int64_t directories) {
	if(files < 0 || directories < 0) {
		return std::string();
	}

	auto part = [](int64_t n, const char* one, const char* many) {
		return std::to_string(n) + " " + (n == 1 ? one : many);
	};

	std::string ret;
	if(directories > 0) {
		ret = part(directories, "folder", "folders");
	}
	if(files > 0) {
		ret += (ret.empty() ? "" : ", ") + part(files, "file", "files");
	}
	return ret.empty() ? "Empty" : ret;
}

json FileTypeUtils::serializeFolderType(int64_t files, int64_t directories) {
	json ret = {
		{ "id", "directory" },
		{ "str", formatFolderContent(files, directories) }
	};

	if(files >= 0 && directories >= 0) {
		ret["files"] = files;
		ret["directories"] = directories;
	}
	return ret;
}

}
}
