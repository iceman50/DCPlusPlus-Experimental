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

#ifndef DCPLUSPLUS_DCPP_WEB_DOWNLOAD_UTILS_H
#define DCPLUSPLUS_DCPP_WEB_DOWNLOAD_UTILS_H

#include <dcpp/hash/value/MerkleTree.h>
#include <dcpp/queue/QueueItem.h>
#include <dcpp/web/api/Json.h>

#include <string>

namespace dcpp {

class QueueManager;

namespace web {

class Session;

/** Reading the parts of a request that start a download, shared by the modules that do. */
namespace DownloadUtils {

/** The priority a request names, as the API numbers it: -1 (the default) when it names none. */
int readPriority(const json& body);
/** "Normal", "High"...: the name of an API priority. */
const char* priorityText(int id);
/** { id, str, auto } */
json serializePriority(int id);
/** The priority of the core for an API one (never the default, which the queue treats as automatic). */
QueueItem::Priority corePriority(int api);

std::string withSeparator(std::string folder);
std::string toLocalSeparators(std::string path);

/** The folder to download to: the request's (with %[username] and the like filled in), or the client's download folder. */
std::string readTargetDirectory(const json& body, const Session* session);
/** The name to give the download. When the request has none, defaultName is used; without a default the field is required. */
std::string readTargetName(const json& body, const std::string& defaultName = std::string());
TTHValue readTTH(const json& body, const std::string& field = "tth");

/** The queue; refuses (503) when the client has none. */
QueueManager& queueManager();

}

}
}

#endif
