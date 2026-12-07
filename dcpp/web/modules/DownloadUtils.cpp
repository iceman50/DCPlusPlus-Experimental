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
#include <dcpp/web/modules/DownloadUtils.h>

#include <dcpp/core/io/File.h>
#include <dcpp/queue/QueueManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/api/ApiModule.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>
#include <dcpp/web/modules/QueueService.h>

#include <algorithm>

namespace dcpp {
namespace web {
namespace DownloadUtils {

/** The priority a request names: -1 (the default) when it names none. */
int readPriority(const json& body) {
	return JsonUtil::getOptionalRangeField<int>("priority", body, false, -1, 6).value_or(-1);
}

QueueItem::Priority corePriority(int api) {
	auto p = QueueService::fromApiPriority(api);
	return p == QueueItem::DEFAULT ? QueueItem::NORMAL : p;
}

const char* priorityText(int id) {
	switch(id) {
	case 0:
	case 1: return "Paused";
	case 2: return "Lowest";
	case 3: return "Low";
	case 4: return "Normal";
	case 5: return "High";
	case 6: return "Highest";
	}
	return "Normal";
}

json serializePriority(int id) {
	return { { "id", id }, { "str", priorityText(id) }, { "auto", false } };
}

std::string withSeparator(std::string folder) {
	if(!folder.empty() && folder.back() != PATH_SEPARATOR) {
		folder += PATH_SEPARATOR;
	}
	return folder;
}

std::string toLocalSeparators(std::string path) {
	std::replace(path.begin(), path.end(), PATH_SEPARATOR == '\\' ? '/' : '\\', PATH_SEPARATOR);
	return path;
}

/** The folder to download to: the request's, or the client's download folder. */
std::string readTargetDirectory(const json& body, const Session* session) {
	auto dir = JsonUtil::getOptionalFieldDefault<std::string>("target_directory", body, SETTING(DOWNLOAD_DIRECTORY));
	ParamMap params;
	params["username"] = session->getUser()->getUserName();
	dir = Util::formatParams(dir, params);
	dir = toLocalSeparators(dir);
	if(dir.empty()) {
		JsonUtil::throwError("target_directory", JsonException::ERROR_INVALID, "No download folder is set");
	}
	if(!File::isAbsolute(dir)) {
		JsonUtil::throwError("target_directory", JsonException::ERROR_INVALID, "The target directory must be an absolute path");
	}
	return withSeparator(dir);
}

std::string readTargetName(const json& body, const std::string& defaultName) {
	auto name = defaultName.empty() ? JsonUtil::getField<std::string>("target_name", body, false) : JsonUtil::getOptionalFieldDefault<std::string>("target_name", body, defaultName);
	name = Util::validateFileName(name);
	if(name.empty() || name == "." || name == "..") {
		JsonUtil::throwError("target_name", JsonException::ERROR_INVALID, "Invalid name");
	}
	return name;
}

TTHValue readTTH(const json& body, const std::string& field) {
	const auto tth = JsonUtil::getField<std::string>(field, body, false);
	if(!ApiModule::Param::base32(field).matches(tth)) {
		JsonUtil::throwError(field, JsonException::ERROR_INVALID, "Invalid TTH");
	}
	return TTHValue(tth);
}

QueueManager& queueManager() {
	auto qm = QueueManager::getInstance();
	if(!qm) {
		throw RequestException(status::service_unavailable, "The queue isn't available");
	}
	return *qm;
}

}
}
}
