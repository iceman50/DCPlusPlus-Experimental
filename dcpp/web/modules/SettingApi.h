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

#ifndef DCPLUSPLUS_DCPP_WEB_SETTING_API_H
#define DCPLUSPLUS_DCPP_WEB_SETTING_API_H

#include <dcpp/web/api/ApiModule.h>
#include <dcpp/web/api/ApiSettingItem.h>

namespace dcpp {
namespace web {

/** "settings": reading and changing settings by key. The web server's own settings and the client's. */
class SettingApi : public ApiModule {
public:
	explicit SettingApi(Session* session);

	/**
	 * Called, on the core thread, after the client's own settings were changed through the API and saved. The
	 * argument has what needs doing about it (CoreSettings::Effect flags): this is where the application
	 * applies what a settings window would.
	 */
	typedef std::function<void (unsigned)> CoreSettingsChanged;
	static void setCoreSettingsChanged(CoreSettingsChanged f);

private:
	int handleGetDefinitions(ApiRequest& request);
	int handleGetValues(ApiRequest& request);
	int handleSetValues(ApiRequest& request);
	int handleResetValues(ApiRequest& request);
	int handleGetDefaults(ApiRequest& request);
	int handleSetDefaults(ApiRequest& request);

	/** Run the work, on the core thread when it touches the client's settings: the response body or null for none. */
	int run(ApiRequest& request, const std::vector<ApiSettingItem*>& items, std::function<json ()> work);

	ApiSettingItem* findItem(const std::string& key);
	std::vector<ApiSettingItem*> parseKeys(const json& body);
};

}
}

#endif
