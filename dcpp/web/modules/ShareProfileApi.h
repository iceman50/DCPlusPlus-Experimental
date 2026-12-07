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

#ifndef DCPLUSPLUS_DCPP_WEB_SHARE_PROFILE_API_H
#define DCPLUSPLUS_DCPP_WEB_SHARE_PROFILE_API_H

#include <dcpp/web/api/ApiModule.h>

#include <set>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

/**
 * "share_profiles": the share profiles of the reference API. This client has one share, and a favorite hub
 * may share some of its folders instead of all of them. So the profiles are the default (id 0, everything)
 * and one for each different set of folders that favorite hubs share. The custom ones are made up from the
 * favorite hubs: they are read here, and changed in the hubs' share settings, so adding, changing and
 * removing profiles isn't available.
 */
class ShareProfileApi : public SubscribableApiModule {
public:
	explicit ShareProfileApi(Session* session);

	/** The id of the one profile. */
	static const int DEFAULT_PROFILE = 0;
	static json serializeProfile();
	/** The profile as other items name it: { id, str }. */
	static json serializeProfileSimple();
	/** The profile a hub shares with: the default, or the custom one of its favorite. */
	static json serializeProfileSimple(const std::string& hubUrl);
	/** The profiles a shared folder is in, as { id, str }: the default and the custom ones that have the folder. */
	static json serializeRootProfiles(const std::string& realPath);
	/** Whether the number is the id of a profile (the default, or a custom one). */
	static bool isProfile(int id);
	/** Whether the shared folder is in the profile with the id. */
	static bool isRootInProfile(const std::string& realPath, int id);

private:
	int handleGetProfiles(ApiRequest& request);
	int handleGetProfile(ApiRequest& request);
	int handleGetDefaultProfile(ApiRequest& request);
	int handleSetDefaultProfile(ApiRequest& request);
	int handleUnsupported(ApiRequest& request);

	/** A profile made from the shared folders of favorite hubs. */
	struct Custom {
		int id;
		std::string name;
		std::set<std::string> directories;
		/** A hub that has it (its size and files are what that hub shares). */
		std::string hubUrl;
	};
	static std::vector<Custom> getCustomProfiles();
	static int idOf(const std::set<std::string>& directories);
	static std::string nameOf(const std::set<std::string>& directories);
	static json serializeCustom(const Custom& profile);
};

}
}

#endif
