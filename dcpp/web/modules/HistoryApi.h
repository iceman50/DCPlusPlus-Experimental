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

#ifndef DCPLUSPLUS_DCPP_WEB_HISTORY_API_H
#define DCPLUSPLUS_DCPP_WEB_HISTORY_API_H

#include <dcpp/web/api/ApiModule.h>
#include <dcpp/web/modules/HistoryStore.h>

namespace dcpp {
namespace web {

/** "histories": remembered strings (search texts, download targets) and recently opened hubs, chats and file lists. */
class HistoryApi : public ApiModule {
public:
	explicit HistoryApi(Session* session);
	~HistoryApi() override;

	static json serializeRecent(const HistoryStore::Recent& recent);

private:
	int handleGetStrings(ApiRequest& request);
	int handlePostString(ApiRequest& request);
	int handleDeleteStrings(ApiRequest& request);

	int handleGetRecents(ApiRequest& request);
	int handleSearchRecents(ApiRequest& request);
	int handleClearRecents(ApiRequest& request);

	HistoryStore::StringType getStringType(ApiRequest& request) const;
	HistoryStore::RecentType getRecentType(ApiRequest& request) const;
	HistoryStore& store() const;
};

}
}

#endif
