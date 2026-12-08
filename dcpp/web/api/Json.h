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

#ifndef DCPLUSPLUS_DCPP_WEB_JSON_H
#define DCPLUSPLUS_DCPP_WEB_JSON_H

#include <dcpp/web/third_party/nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace dcpp {
namespace web {

using json = nlohmann::json;
using std::string;

/** The text of a JSON value. Bytes that aren't valid UTF-8 (a peer's chat text, a file name) are replaced instead of making this throw. */
inline string dumpJson(const json& value, int indent = -1) {
	return value.dump(indent, ' ', false, json::error_handler_t::replace);
}

/**
 * The deepest nesting accepted from a client. Copying and writing a JSON value recurse once per level, so a
 * message of nothing but opening brackets would run the program out of stack.
 */
constexpr size_t maxJsonDepth = 128;

/** Parse text a client sent; throws std::exception for bad JSON and for JSON nested deeper than maxJsonDepth. */
inline json parseClientJson(const string& text) {
	size_t depth = 0;
	bool inString = false;
	for(size_t i = 0; i < text.size(); ++i) {
		const char c = text[i];
		if(inString) {
			if(c == '\\') {
				++i;
			} else if(c == '"') {
				inString = false;
			}
		} else if(c == '"') {
			inString = true;
		} else if(c == '[' || c == '{') {
			if(++depth > maxJsonDepth) {
				throw std::invalid_argument("The JSON is nested too deeply");
			}
		} else if((c == ']' || c == '}') && depth > 0) {
			--depth;
		}
	}
	return json::parse(text);
}

/** HTTP status codes as the API uses them (the same numbers go in WebSocket responses). */
namespace status {
	constexpr int ok = 200;
	constexpr int no_content = 204;
	constexpr int bad_request = 400;
	constexpr int unauthorized = 401;
	constexpr int forbidden = 403;
	constexpr int not_found = 404;
	constexpr int method_not_allowed = 405;
	constexpr int not_acceptable = 406;
	constexpr int request_timeout = 408;
	constexpr int conflict = 409;
	constexpr int payload_too_large = 413;
	constexpr int precondition_failed = 412;
	constexpr int expectation_failed = 417;
	constexpr int unprocessable_entity = 422;
	constexpr int precondition_required = 428;
	constexpr int too_many_requests = 429;
	constexpr int internal_server_error = 500;
	constexpr int not_implemented = 501;
	constexpr int service_unavailable = 503;

	/** A handler returns this when it answers later through ApiRequest::defer(). */
	constexpr int deferred = 303;

	inline bool isOk(int code) noexcept { return code >= 200 && code <= 299; }
}

/** A request field is missing or has a value the API refuses. Answered with 422 and the field's name. */
class JsonException : public std::runtime_error {
public:
	enum ErrorType {
		ERROR_MISSING,
		ERROR_INVALID,
		ERROR_EXISTS
	};

	JsonException(const string& field, ErrorType type, const string& message) :
		std::runtime_error(message), fieldName(field), errorType(type) { }

	const string& getField() const noexcept { return fieldName; }
	ErrorType getType() const noexcept { return errorType; }

	json toJSON() const {
		const char* code = "invalid";
		if(errorType == ERROR_MISSING) {
			code = "missing_field";
		} else if(errorType == ERROR_EXISTS) {
			code = "already_exists";
		}

		return {
			{ "message", what() },
			{ "field", fieldName },
			{ "code", code }
		};
	}

private:
	string fieldName;
	ErrorType errorType;
};

/** A request that can't be served, with the status to answer with. */
class RequestException : public std::runtime_error {
public:
	RequestException(int code, const string& message) : std::runtime_error(message), statusCode(code) { }
	int getCode() const noexcept { return statusCode; }

private:
	int statusCode;
};

/** Reading typed values out of a request body, with the errors the API reports for bad ones. */
namespace JsonUtil {

[[noreturn]] inline void throwError(const string& field, JsonException::ErrorType type, const string& message) {
	throw JsonException(field, type, message);
}

inline bool isEmptyValue(const string& v) { return v.empty(); }
template<typename T>
inline bool isEmptyValue(const std::vector<T>& v) { return v.empty(); }
inline bool isEmptyValue(const json& v) { return v.is_null() || ((v.is_array() || v.is_object() || v.is_string()) && v.empty()); }
template<typename T>
inline bool isEmptyValue(const T&) { return false; }

/** The value of a field, or a null JSON value when it is missing (a request without a body counts as having no fields). */
inline const json& rawField(const string& name, const json& body, bool throwIfMissing) {
	static const json nothing;
	if(body.is_object()) {
		auto i = body.find(name);
		if(i != body.end()) {
			return *i;
		}
	}

	if(throwIfMissing) {
		throwError(name, JsonException::ERROR_MISSING, "Field is missing");
	}
	return nothing;
}

template<typename T>
T parseValue(const string& name, const json& value, bool allowEmpty = true) {
	if(value.is_null()) {
		if(!allowEmpty) {
			throwError(name, JsonException::ERROR_INVALID, "Field can't be null");
		}
		return T();
	}

	T ret;
	try {
		if constexpr(std::is_unsigned<T>::value && !std::is_same<T, bool>::value) {
			if(value.is_number_integer() && !value.is_number_unsigned() && value.template get<int64_t>() < 0) {
				throwError(name, JsonException::ERROR_INVALID, "Value can't be negative");
			}
		}

		if constexpr(std::is_arithmetic<T>::value && !std::is_same<T, bool>::value) {
			if(!value.is_number()) {
				throwError(name, JsonException::ERROR_INVALID, "Field must be a number");
			}
		}

		if constexpr(std::is_integral<T>::value && !std::is_same<T, bool>::value) {
			// get<T>() would quietly cut a large number short, and converting a huge fraction is undefined.
			constexpr auto low = std::numeric_limits<T>::min();
			constexpr auto high = std::numeric_limits<T>::max();
			bool fits;
			if(value.is_number_unsigned()) {
				fits = value.template get<uint64_t>() <= static_cast<uint64_t>(high);
			} else if(value.is_number_integer()) {
				const auto v = value.template get<int64_t>();
				fits = v >= static_cast<int64_t>(low) && (v < 0 || static_cast<uint64_t>(v) <= static_cast<uint64_t>(high));
			} else {
				const auto v = value.template get<double>();
				fits = v >= static_cast<double>(low) && v < static_cast<double>(high) + 1.0;
			}
			if(!fits) {
				throwError(name, JsonException::ERROR_INVALID, "Value is out of range");
			}
		}

		ret = value.template get<T>();
	} catch(const JsonException&) {
		throw;
	} catch(const std::exception& e) {
		throwError(name, JsonException::ERROR_INVALID, e.what());
	}

	if(!allowEmpty && isEmptyValue(ret)) {
		throwError(name, JsonException::ERROR_INVALID, "Field can't be empty");
	}

	return ret;
}

/** The field's value; a missing field is an error. */
template<typename T>
T getField(const string& name, const json& body, bool allowEmpty = true) {
	return parseValue<T>(name, rawField(name, body, true), allowEmpty);
}

/** The field's value, or nothing when it is missing, null or empty. With throwIfMissing a missing field is an error. */
template<typename T>
std::optional<T> getOptionalField(const string& name, const json& body, bool throwIfMissing = false) {
	if(throwIfMissing) {
		return getField<T>(name, body, false);
	}

	const auto& value = rawField(name, body, false);
	if(value.is_null()) {
		return std::nullopt;
	}

	auto ret = parseValue<T>(name, value, true);
	if(isEmptyValue(ret)) {
		return std::nullopt;
	}
	return ret;
}

template<typename T>
T getOptionalFieldDefault(const string& name, const json& body, const T& fallback) {
	auto v = getOptionalField<T>(name, body);
	return v ? *v : fallback;
}

template<typename T>
void validateRange(const string& name, const T& value, int64_t min, int64_t max) {
	if(static_cast<int64_t>(value) < min || static_cast<int64_t>(value) > max) {
		throwError(name, JsonException::ERROR_INVALID, "Value " + std::to_string(value) + " is not in range " +
			std::to_string(min) + " - " + std::to_string(max));
	}
}

template<typename T>
T getRangeField(const string& name, const json& body, int64_t min, int64_t max = std::numeric_limits<T>::max()) {
	auto value = getField<T>(name, body, true);
	validateRange(name, value, min, max);
	return value;
}

template<typename T>
std::optional<T> getOptionalRangeField(const string& name, const json& body, bool throwIfMissing, int64_t min, int64_t max = std::numeric_limits<T>::max()) {
	auto value = getOptionalField<T>(name, body, throwIfMissing);
	if(value) {
		validateRange(name, *value, min, max);
	}
	return value;
}

template<typename T>
T getRangeFieldDefault(const string& name, const json& body, T fallback, int64_t min, int64_t max = std::numeric_limits<T>::max()) {
	auto v = getOptionalRangeField<T>(name, body, false, min, max);
	return v ? *v : fallback;
}

/** A string field that has to be one of a few values. */
inline std::optional<string> getOptionalEnumField(const string& name, const json& body, bool throwIfMissing, const std::vector<string>& allowed) {
	auto value = getOptionalField<string>(name, body, throwIfMissing);
	if(value && std::find(allowed.begin(), allowed.end(), *value) == allowed.end()) {
		string list;
		for(const auto& a: allowed) {
			list += (list.empty() ? "\"" : ", \"") + a + "\"";
		}
		throwError(name, JsonException::ERROR_INVALID, "Value \"" + *value + "\" isn't valid (allowed values: " + list + ")");
	}
	return value;
}

inline string getEnumFieldDefault(const string& name, const json& body, const string& fallback, const std::vector<string>& allowed) {
	auto v = getOptionalEnumField(name, body, false, allowed);
	return v ? *v : fallback;
}

}

}
}

#endif
