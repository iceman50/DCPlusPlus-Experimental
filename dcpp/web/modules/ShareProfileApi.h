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

namespace dcpp {
namespace web {

/**
 * "share_profiles": this client has one share, so there is one profile (the default, id 0). Reading it works
 * like the reference API; adding, changing and removing profiles isn't available.
 */
class ShareProfileApi : public SubscribableApiModule {
public:
	explicit ShareProfileApi(Session* session);

	/** The id of the one profile. */
	static const int DEFAULT_PROFILE = 0;
	static json serializeProfile();
	/** The profile as other items name it: { id, str }. */
	static json serializeProfileSimple();

private:
	int handleGetProfiles(ApiRequest& request);
	int handleGetProfile(ApiRequest& request);
	int handleGetDefaultProfile(ApiRequest& request);
	int handleSetDefaultProfile(ApiRequest& request);
	int handleUnsupported(ApiRequest& request);
};

}
}

#endif
