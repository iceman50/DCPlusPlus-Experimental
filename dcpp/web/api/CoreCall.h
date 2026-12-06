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

#ifndef DCPLUSPLUS_DCPP_WEB_CORE_CALL_H
#define DCPLUSPLUS_DCPP_WEB_CORE_CALL_H

#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/ApiRequest.h>
#include <dcpp/web/api/Json.h>
#include <dcpp/web/api/Session.h>

#include <functional>
#include <stdexcept>

namespace dcpp {
namespace web {

/**
 * Answer a request with the result of work that has to run on the core thread (see WebServerManager::runOnCore).
 * The work returns the response body (null for none) and reports a problem by throwing RequestException,
 * JsonException or any std::exception (which is a server error).
 */
inline int answerFromCore(ApiRequest& request, std::function<json ()> work) {
	auto complete = request.defer();
	request.getSession()->getServer()->runOnCore([complete, work = std::move(work)] {
		try {
			auto result = work();
			complete(result.is_null() ? status::no_content : status::ok, result, json());
		} catch(const RequestException& e) {
			complete(e.getCode(), json(), ApiRequest::toResponseErrorStr(e.what()));
		} catch(const JsonException& e) {
			complete(status::unprocessable_entity, json(), e.toJSON());
		} catch(const std::exception& e) {
			complete(status::internal_server_error, json(), ApiRequest::toResponseErrorStr(e.what()));
		}
	});

	return status::deferred;
}

}
}

#endif
