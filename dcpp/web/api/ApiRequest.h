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

#ifndef DCPLUSPLUS_DCPP_WEB_API_REQUEST_H
#define DCPLUSPLUS_DCPP_WEB_API_REQUEST_H

#include <dcpp/web/api/Forward.h>
#include <dcpp/web/api/Json.h>

#include <deque>
#include <functional>
#include <map>

namespace dcpp {
namespace web {

enum RequestMethod {
	METHOD_POST,
	METHOD_GET,
	METHOD_PUT,
	METHOD_DELETE,
	METHOD_PATCH,
	/** For a handler that takes any method (one that passes the request on to a sub-module). */
	METHOD_FORWARD,
	METHOD_LAST
};

/** Answers a deferred request: status, data, error. Safe to call from any thread, once. */
typedef std::function<void (int, const json&, const json&)> ApiCompletionF;

/**
 * One call to the API, from an HTTP request or a WebSocket message: "<method> /api/v<N>/<module>/<path...>"
 * with an optional JSON body. The handler reads the parameters and the body and sets either a
 * response body or an error message; it returns the status code.
 */
class ApiRequest {
public:
	typedef std::deque<std::string> PathTokenList;
	typedef std::map<std::string, std::string> NamedParamMap;
	/** Gives the handler a way to answer later; see defer(). */
	typedef std::function<ApiCompletionF ()> DeferF;

	/**
	 * @param url the path, starting with /api (the part after it is split at slashes and each piece decoded)
	 * @throws std::invalid_argument when the path or method can't be an API call
	 */
	ApiRequest(const std::string& url, const std::string& method, json&& body, const SessionPtr& session, DeferF deferF = nullptr);

	int getApiVersion() const noexcept { return apiVersion; }
	const std::string& getApiModule() const noexcept { return apiModule; }
	RequestMethod getMethod() const noexcept { return method; }
	const std::string& getMethodStr() const noexcept { return methodStr; }
	const std::string& getRequestPath() const noexcept { return path; }

	const PathTokenList& getPathTokens() const noexcept { return pathTokens; }
	const std::string& getPathTokenAt(size_t index) const;
	/** Drop path pieces from the front: used when passing the request on to a sub-module. */
	void popParam(size_t count = 1) noexcept;

	void setNamedParams(const NamedParamMap& params) { namedParameters = params; }
	/** The named parameters were checked by the handler's matchers, so these don't fail. */
	const std::string& getStringParam(const std::string& name) const;
	size_t getTokenParam(const std::string& name = "id_param") const;
	int getRangeParam(const std::string& name) const;
	int64_t getSizeParam(const std::string& name) const;

	bool hasRequestBody() const noexcept { return !requestJson.is_null(); }
	const json& getRequestBody() const noexcept { return requestJson; }

	void setResponseBody(const json& response) { responseData = response; }
	void setResponseErrorStr(const std::string& message) { responseError = toResponseErrorStr(message); }
	void setResponseErrorJson(const json& error) { responseError = error; }
	static json toResponseErrorStr(const std::string& message) { return { { "message", message } }; }

	const json& getResponseBody() const noexcept { return responseData; }
	const json& getResponseError() const noexcept { return responseError; }
	bool hasErrorMessage() const noexcept { return !responseError.is_null(); }

	const SessionPtr& getSession() const noexcept { return session; }

	/**
	 * Answer later: call this, return status::deferred, and call the returned function with the
	 * result when it is ready. Without a way to defer (internal calls) it throws RequestException.
	 */
	ApiCompletionF defer() const;
	bool canDefer() const noexcept { return static_cast<bool>(deferF); }

private:
	SessionPtr session;
	std::string path;
	std::string methodStr;
	PathTokenList pathTokens;
	NamedParamMap namedParameters;
	int apiVersion = -1;
	std::string apiModule;
	RequestMethod method = METHOD_LAST;
	json requestJson;
	json responseData;
	json responseError;
	DeferF deferF;
};

}
}

#endif
