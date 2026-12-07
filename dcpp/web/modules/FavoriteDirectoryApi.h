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

#ifndef DCPLUSPLUS_DCPP_WEB_FAVORITE_DIRECTORY_API_H
#define DCPLUSPLUS_DCPP_WEB_FAVORITE_DIRECTORY_API_H

#include <dcpp/core/header/typedefs.h>
#include <dcpp/favorites/FavoriteManagerListener.h>
#include <dcpp/web/api/ApiModule.h>

namespace dcpp {
namespace web {

/** "favorite_directories": the download folders saved with a name. */
class FavoriteDirectoryApi : public SubscribableApiModule, private FavoriteManagerListener {
public:
	explicit FavoriteDirectoryApi(Session* session);
	~FavoriteDirectoryApi() override;

	/** The id of a directory in the API: the hash of its path, as the reference API makes it. */
	static std::string makeId(const std::string& path);
	/** On the core thread. */
	static json serializeDirectories();
	static json serializeDirectory(const StringPair& directory);

private:
	int handleGetGroupedDirectories(ApiRequest& request);
	int handleGetDirectories(ApiRequest& request);
	int handleAddDirectory(ApiRequest& request);
	int handleGetDirectory(ApiRequest& request);
	int handleUpdateDirectory(ApiRequest& request);
	int handleRemoveDirectory(ApiRequest& request);

	void on(FavoriteManagerListener::FavoriteDirectoriesUpdated) noexcept override;
};

}
}

#endif
