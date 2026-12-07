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

#ifndef DCPLUSPLUS_DCPP_WEB_HASH_API_H
#define DCPLUSPLUS_DCPP_WEB_HASH_API_H

#include <dcpp/core/header/typedefs.h>
#include <dcpp/hash/HashManagerListener.h>
#include <dcpp/web/api/ApiModule.h>

#include <memory>

namespace dcpp {
namespace web {

class Timer;

/** "hash": the hashing of shared files and the hash database. */
class HashApi : public SubscribableApiModule, private HashManagerListener {
public:
	explicit HashApi(Session* session);
	~HashApi() override;

private:
	int handleGetDbStatus(ApiRequest& request);
	int handleOptimize(ApiRequest& request);
	int handleGetStats(ApiRequest& request);
	int handlePause(ApiRequest& request);
	int handleResume(ApiRequest& request);
	int handleUnsupported(ApiRequest& request);

	static json serializeStatus(bool maintenanceRunning);
	json serializeStats() const;
	void onTimer();

	void on(TTHDone, const std::string& fileName, const TTHValue& root, int64_t size, uint32_t timestamp, uint64_t jobId) noexcept override;
	void on(TTHFailed, const std::string& fileName, int64_t size, uint32_t timestamp, uint64_t jobId, Failure reason, const std::string& detail) noexcept override;
	void on(MaintenanceStarted) noexcept override;
	void on(MaintenanceFinished) noexcept override;

	std::shared_ptr<Timer> timer;

	// What the timer saw last, to make speed and "added" totals; used by the timer only.
	uint64_t lastBytesLeft = 0;
	size_t lastFilesLeft = 0;
	uint64_t addedBytes = 0;
	uint64_t addedFiles = 0;
	uint64_t sessionStart = 0;
	uint64_t speed = 0;
	json previousStats;
};

}
}

#endif
