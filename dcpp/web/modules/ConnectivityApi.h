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

#ifndef DCPLUSPLUS_DCPP_WEB_CONNECTIVITY_API_H
#define DCPLUSPLUS_DCPP_WEB_CONNECTIVITY_API_H

#include <dcpp/connectivity/ConnectivityManager.h>
#include <dcpp/web/api/ApiModule.h>

#include <atomic>

namespace dcpp {
namespace web {

/** "connectivity": the connection mode, the ports in use and the connection detection. */
class ConnectivityApi : public SubscribableApiModule, private ConnectivityManagerListener {
public:
	explicit ConnectivityApi(Session* session);
	~ConnectivityApi() override;

	static json serializeStatus(bool v6);

private:
	int handleGetStatus(ApiRequest& request);
	int handleDetect(ApiRequest& request);

	void on(ConnectivityManagerListener::Message, const std::string& message) noexcept override;
	void on(ConnectivityManagerListener::Started) noexcept override;
	void on(ConnectivityManagerListener::Finished) noexcept override;

	std::atomic<int> nextMessageId;
};

}
}

#endif
