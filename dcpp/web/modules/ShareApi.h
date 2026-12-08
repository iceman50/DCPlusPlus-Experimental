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

#ifndef DCPLUSPLUS_DCPP_WEB_SHARE_API_H
#define DCPLUSPLUS_DCPP_WEB_SHARE_API_H

#include <dcpp/share/ShareManager.h>
#include <dcpp/share/ShareManagerListener.h>
#include <dcpp/web/api/AsyncStrand.h>
#include <dcpp/web/api/ApiModule.h>

#include <atomic>
#include <map>

namespace dcpp {
namespace web {

/** "share": the share as a whole: statistics, refreshing, lookups by path and hash, and temporary shares. */
class ShareApi : public SubscribableApiModule, private ShareManagerListener {
public:
	explicit ShareApi(Session* session);
	~ShareApi() override;

private:
	int handleGetGroupedRootPaths(ApiRequest& request);
	int handleGetStats(ApiRequest& request);
	int handleFindDupePaths(ApiRequest& request);
	int handleSearch(ApiRequest& request);
	int handleValidatePath(ApiRequest& request);
	int handleIsPathShared(ApiRequest& request);

	int handleGetDirectoryContentByReal(ApiRequest& request);
	int handleGetDirectoryByReal(ApiRequest& request);
	int handleGetFileByReal(ApiRequest& request);
	int handleGetFilesByTTH(ApiRequest& request);

	int handleRefreshShare(ApiRequest& request);
	int handleRefreshPaths(ApiRequest& request);
	int handleRefreshVirtualPath(ApiRequest& request);
	int handleGetRefreshTasks(ApiRequest& request);
	int handleAbortRefresh(ApiRequest& request);
	int handleAbortRefreshTask(ApiRequest& request);

	int handleGetExcludes(ApiRequest& request);

	int handleGetTempShares(ApiRequest& request);
	int handleAddTempShare(ApiRequest& request);
	int handleRemoveTempShare(ApiRequest& request);

	int handleUnsupported(ApiRequest& request);

	static json serializeItem(const ShareManager::ShareItemInfo& item);
	static json serializeTempShare(const ShareManager::TempShareInfo& item);
	static json serializeTask(uint32_t id, bool full, bool running, bool canceled = false);
	/** The answer to a refresh request. @param result "started", "queued" or "exists" (it was waiting already) */
	json refreshReply(const std::string& result) const;

	void on(ShareManagerListener::RefreshStarted, bool full) noexcept override;
	void on(ShareManagerListener::RefreshCompleted) noexcept override;
	void on(ShareManagerListener::TempSharesChanged) noexcept override;

	/** Send what changed in the temporary shares since last time. Runs on the strand. */
	void sendTempShareChanges();

	AsyncStrand strand;
	std::atomic<uint32_t> lastTask { 0 };
	std::atomic<bool> lastFull { false };
	/** The temporary shares the client was told about, by id. Used on the strand only (and before it starts). */
	std::map<uint32_t, json> knownTempShares;
};

}
}

#endif
