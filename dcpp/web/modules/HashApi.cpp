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
#include <dcpp/web/modules/HashApi.h>

#include <dcpp/core/io/File.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/hash/HashManager.h>
#include <dcpp/web/server/Timer.h>
#include <dcpp/hash/value/MerkleTree.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/util/Util.h>

namespace dcpp {
namespace web {

namespace {

const char* failureId(HashManagerListener::Failure reason) {
	switch(reason) {
	case HashManagerListener::Failure::FILE_IO: return "file_io";
	case HashManagerListener::Failure::FILE_CHANGED: return "file_changed";
	case HashManagerListener::Failure::CRC_MISMATCH: return "crc_mismatch";
	case HashManagerListener::Failure::INCOMPLETE: return "incomplete";
	case HashManagerListener::Failure::CANCELLED: return "cancelled";
	case HashManagerListener::Failure::HASH_STORE: return "hash_store";
	case HashManagerListener::Failure::PRIVATE_FILE: return "private_file";
	}
	return "unknown";
}

}

HashApi::HashApi(Session* s) : SubscribableApiModule(s, Access::SHARE_VIEW) {
	createSubscriptions({
		"hash_database_status",
		"hash_statistics",
		"hasher_file_hashed",
		"hasher_file_failed",
		"hasher_directory_finished",
		"hasher_finished"
	});

	handler(Access::SHARE_VIEW, METHOD_GET, { Param::exact("database_status") }, &HashApi::handleGetDbStatus);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::exact("optimize_database") }, &HashApi::handleOptimize);
	handler(Access::SHARE_VIEW, METHOD_GET, { Param::exact("stats") }, &HashApi::handleGetStats);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::exact("pause") }, &HashApi::handlePause);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::exact("resume") }, &HashApi::handleResume);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::exact("stop") }, &HashApi::handleUnsupported);
	handler(Access::SHARE_EDIT, METHOD_POST, { Param::exact("rename_path") }, &HashApi::handleUnsupported);

	sessionStart = GET_TICK();
	HashManager::getInstance()->addListener(this);

	timer = createTimer([this] { onTimer(); }, 1000);
	timer->start(false);
}

HashApi::~HashApi() {
	timer->stop(true);
	HashManager::getInstance()->removeListener(this);
}

json HashApi::serializeStatus(bool maintenanceRunning) {
	// The hash data lives in one database file.
	const auto size = File::getSize(Util::getPath(Util::PATH_USER_CONFIG) + "HashStore.sqlite3");
	return {
		{ "maintenance_running", maintenanceRunning },
		{ "file_index_size", size < 0 ? 0 : size },
		{ "hash_store_size", 0 }
	};
}

json HashApi::serializeStats() const {
	auto hm = HashManager::getInstance();
	std::string current;
	uint64_t bytesLeft = 0;
	size_t filesLeft = 0;
	hm->getStats(current, bytesLeft, filesLeft);

	return {
		{ "hash_speed", speed },
		{ "hash_bytes_left", bytesLeft },
		{ "hash_files_left", filesLeft },
		{ "hash_bytes_added", addedBytes },
		{ "hash_files_added", addedFiles },
		{ "hashers", filesLeft > 0 ? 1 : 0 },
		{ "pause_forced", hm->isHashingPaused() },
		{ "max_hash_speed", SETTING(MAX_HASH_SPEED) }
	};
}

void HashApi::onTimer() {
	auto hm = HashManager::getInstance();
	std::string current;
	uint64_t bytesLeft = 0;
	size_t filesLeft = 0;
	hm->getStats(current, bytesLeft, filesLeft);

	const auto now = GET_TICK();
	if(filesLeft > 0 && lastFilesLeft == 0) {
		// A new round of hashing.
		addedBytes = bytesLeft;
		addedFiles = filesLeft;
		sessionStart = now;
	} else if(filesLeft > 0) {
		if(bytesLeft > lastBytesLeft) {
			addedBytes += bytesLeft - lastBytesLeft;
		}
		if(filesLeft > lastFilesLeft) {
			addedFiles += filesLeft - lastFilesLeft;
		}
	}

	speed = lastBytesLeft > bytesLeft && filesLeft > 0 ? lastBytesLeft - bytesLeft : 0;

	if(filesLeft == 0 && lastFilesLeft > 0) {
		const auto size = addedBytes, files = addedFiles, duration = now - sessionStart;
		maybeSend("hasher_finished", [&] {
			return json({ { "size", size }, { "files", files }, { "directories", 0 }, { "duration", duration }, { "hasher_id", 0 } });
		});
		addedBytes = 0;
		addedFiles = 0;
	}

	lastBytesLeft = bytesLeft;
	lastFilesLeft = filesLeft;

	if(!subscriptionActive("hash_statistics")) {
		return;
	}

	auto stats = serializeStats();
	if(stats == previousStats) {
		return;
	}

	json changed = json::object();
	for(auto i = stats.begin(); i != stats.end(); ++i) {
		if(previousStats.is_null() || !previousStats.contains(i.key()) || previousStats[i.key()] != i.value()) {
			changed[i.key()] = i.value();
		}
	}
	previousStats = stats;
	send("hash_statistics", changed);
}

int HashApi::handleGetDbStatus(ApiRequest& request) {
	request.setResponseBody(serializeStatus(HashManager::getInstance()->isMaintenanceRunning()));
	return status::ok;
}

int HashApi::handleOptimize(ApiRequest& request) {
	auto hm = HashManager::getInstance();
	if(hm->isMaintenanceRunning()) {
		request.setResponseErrorStr("Database maintenance is running already");
		return status::bad_request;
	}

	const auto verify = JsonUtil::getField<bool>("verify", request.getRequestBody());
	auto report = [](const char* what) {
		return [what](bool success, const std::string& error) {
			if(!success || !error.empty()) {
				LogManager::getInstance()->message(std::string("Hash database ") + what + " failed: " + error, LogMessage::SEV_ERROR, "Hash");
			}
		};
	};

	if(verify) {
		hm->verifyHashStoreAsync(true, report("verification"));
	}
	hm->optimizeHashStoreAsync(report("optimization"));
	return status::no_content;
}

int HashApi::handleGetStats(ApiRequest& request) {
	request.setResponseBody(serializeStats());
	return status::ok;
}

int HashApi::handlePause(ApiRequest&) {
	auto hm = HashManager::getInstance();
	if(!hm->isHashingPaused()) {
		hm->pauseHashing();
	}
	return status::no_content;
}

int HashApi::handleResume(ApiRequest&) {
	auto hm = HashManager::getInstance();
	if(hm->isHashingPaused()) {
		hm->resumeHashing();
	}
	return status::no_content;
}

int HashApi::handleUnsupported(ApiRequest& request) {
	request.setResponseErrorStr("This action isn't available in this client");
	return status::not_implemented;
}

void HashApi::on(TTHDone, const std::string& fileName, const TTHValue& root, int64_t size, uint32_t, uint64_t) noexcept {
	if(!subscriptionActive("hasher_file_hashed")) {
		return;
	}

	json data = { { "path", fileName }, { "tth", root.toBase32() }, { "size", size }, { "hasher_id", 0 } };
	addAsyncTask([this, data] { maybeSend("hasher_file_hashed", [&] { return data; }); });
}

void HashApi::on(TTHFailed, const std::string& fileName, int64_t, uint32_t, uint64_t, Failure reason, const std::string& detail) noexcept {
	if(!subscriptionActive("hasher_file_failed")) {
		return;
	}

	json data = { { "path", fileName }, { "error_id", failureId(reason) }, { "message", detail }, { "hasher_id", 0 } };
	addAsyncTask([this, data] { maybeSend("hasher_file_failed", [&] { return data; }); });
}

void HashApi::on(MaintenanceStarted) noexcept {
	if(!subscriptionActive("hash_database_status")) {
		return;
	}

	addAsyncTask([this] { maybeSend("hash_database_status", [] { return serializeStatus(true); }); });
}

void HashApi::on(MaintenanceFinished) noexcept {
	if(!subscriptionActive("hash_database_status")) {
		return;
	}

	addAsyncTask([this] { maybeSend("hash_database_status", [] { return serializeStatus(false); }); });
}

}
}
