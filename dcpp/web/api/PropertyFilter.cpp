/*
 * Copyright (C) 2011-2024 AirDC++ Project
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

#include "stdinc.h"
#include <dcpp/web/api/PropertyFilter.h>

#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>

#include <algorithm>
#include <stdexcept>

namespace dcpp {
namespace web {

namespace {

std::atomic<FilterToken> lastFilterToken { 0 };

// The position where the pattern ends with the unit, or npos.
size_t findUnit(const std::string& pattern, const std::string& unit) {
	if(pattern.size() < unit.size() || pattern.compare(pattern.size() - unit.size(), unit.size(), unit) != 0) {
		return std::string::npos;
	}
	return pattern.size() - unit.size();
}

// The position of the next UTF-8 character.
size_t nextCharacter(const std::string& text, size_t pos) {
	do {
		++pos;
	} while(pos < text.size() && (static_cast<unsigned char>(text[pos]) & 0xC0) == 0x80);
	return pos;
}

// "*" is any text and "?" any one character; the pattern may match anywhere in the text. This is
// not done with std::regex, which recurses once per character of text that others have sent.
bool matchWildcard(const std::string& pattern, const std::string& text) {
	size_t p = 0, t = 0;
	size_t afterStar = 0, resume = 0;
	while(p < pattern.size()) {
		if(pattern[p] == '*') {
			afterStar = ++p;
			resume = t;
		} else if(t < text.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
			t = pattern[p] == '?' ? nextCharacter(text, t) : t + 1;
			++p;
		} else if(resume < text.size()) {
			// Let the last "*" (or the start) cover one more character and try again.
			p = afterStar;
			t = resume = nextCharacter(text, resume);
		} else {
			return false;
		}
	}
	return true;
}

// A repeat count makes the engine copy what it covers that many times, and it walks the copies
// recursively, so "(){30000}" would overflow the stack.
bool repeatsTooMuch(const std::string& pattern) {
	constexpr uint64_t limit = 4096;

	uint64_t copies = 1;
	for(size_t i = 0; i < pattern.size(); ++i) {
		if(pattern[i] != '{') {
			continue;
		}

		uint64_t count = 0, largest = 1;
		for(++i; i < pattern.size() && pattern[i] != '}'; ++i) {
			if(pattern[i] >= '0' && pattern[i] <= '9') {
				count = std::min(count * 10 + (pattern[i] - '0'), limit + 1);
				largest = std::max(largest, count);
			} else {
				count = 0;
			}
		}

		copies *= largest;
		if(copies * pattern.size() > limit) {
			return true;
		}
	}
	return false;
}

}

PropertyFilter::PropertyFilter(const PropertyList& types) :
	id(lastFilterToken++),
	propertyTypes(types),
	propertyCount(static_cast<int>(types.size())),
	currentFilterProperty(static_cast<int>(types.size()))
{ }

void PropertyFilter::clear() noexcept {
	std::unique_lock<std::shared_mutex> l(cs);
	matcher.pattern.clear();
}

void PropertyFilter::setInverse(bool value) noexcept {
	std::unique_lock<std::shared_mutex> l(cs);
	inverse = value;
}

bool PropertyFilter::empty() const noexcept {
	std::shared_lock<std::shared_mutex> l(cs);
	return matcher.pattern.empty();
}

void PropertyFilter::prepare(const std::string& pattern, int method, int property) {
	if(method < 0 || method >= METHOD_LAST) {
		throw std::invalid_argument("Invalid filter method");
	}

	std::unique_lock<std::shared_mutex> l(cs);
	setPattern(pattern);
	if(!usingTypedMethod) {
		defMethod = static_cast<Method>(method);
	}
	currentFilterProperty = property;
	useRegex = false;
	useWildcard = false;

	const bool anyProperty = property < 0 || property >= propertyCount;
	const auto propertyType = anyProperty ? TYPE_TEXT : propertyTypes[property].filterType;

	type = TYPE_TEXT;
	if(anyProperty) {
		if(numComparisonMode != LAST) {
			// A comparison was typed: work out what kind of value it is from the unit.
			type = TYPE_TIME;
			auto ret = prepareTime();

			if(!ret.second) {
				type = TYPE_SIZE;
				ret = prepareSize();
			}

			if(!ret.second) {
				type = TYPE_SPEED;
				ret = prepareSpeed();
			}

			if(!ret.second) {
				type = TYPE_NUMERIC_OTHER;
				numericMatcher = Util::toDouble(matcher.pattern);
			} else {
				numericMatcher = ret.first;
			}
		} else {
			prepareTextMatcher(defMethod);
		}
	} else if(propertyType == TYPE_SIZE) {
		type = TYPE_SIZE;
		numericMatcher = prepareSize().first;
	} else if(propertyType == TYPE_TIME) {
		type = TYPE_TIME;
		numericMatcher = prepareTime().first;
	} else if(propertyType == TYPE_SPEED) {
		type = TYPE_SPEED;
		numericMatcher = prepareSpeed().first;
	} else if(propertyType == TYPE_NUMERIC_OTHER || propertyType == TYPE_LIST_NUMERIC) {
		type = TYPE_NUMERIC_OTHER;
		numericMatcher = Util::toDouble(matcher.pattern);
	} else {
		prepareTextMatcher(defMethod);
	}
}

void PropertyFilter::prepareTextMatcher(int method) {
	if(matcher.pattern.empty()) {
		return;
	}

	if((method == REGEX || method == WILDCARD) && matcher.pattern.size() > maxRegexLength) {
		matcher.pattern.clear();
		throw std::invalid_argument("The pattern is too long");
	}

	switch(method) {
	case REGEX: {
		if(repeatsTooMuch(matcher.pattern)) {
			matcher.pattern.clear();
			throw std::invalid_argument("The pattern repeats too much");
		}

		auto flags = std::regex::ECMAScript;
#ifdef __GLIBCXX__
		// The default engine backtracks and recurses once per character: a long description sent
		// by another user would overflow the stack. This one does neither, but it has no back
		// references (they are refused here).
		flags |= std::regex_constants::__polynomial;
#endif
		try {
			regex.assign(matcher.pattern, flags);
		} catch(const std::regex_error&) {
			// Drop the pattern instead of keeping something stale.
			matcher.pattern.clear();
			throw std::invalid_argument("Invalid regular expression");
		}
		useRegex = true;
		break;
	}
	case WILDCARD:
		wildcard = Text::toLower(matcher.pattern);
		useWildcard = true;
		break;
	case EXACT:
		matcher.setMethod(StringMatch::EXACT);
		matcher.prepare();
		break;
	default:
		matcher.setMethod(StringMatch::PARTIAL);
		matcher.prepare();
	}
}

bool PropertyFilter::matchAnyColumn(const NumericFunction& numericF, const InfoFunction& infoF) const {
	if(numComparisonMode == LAST) {
		for(int i = 0; i < propertyCount; ++i) {
			if(propertyTypes[i].filterType == type && matchText(i, infoF)) {
				return true;
			}
		}
	} else {
		for(int i = 0; i < propertyCount; ++i) {
			if(type == propertyTypes[i].filterType && matchNumeric(i, numericF)) {
				return true;
			}
		}
	}

	return false;
}

bool PropertyFilter::match(const NumericFunction& numericF, const InfoFunction& infoF, const CustomFilterFunction& customF) const {
	// The caller holds the lock (see Matcher).
	if(matcher.pattern.empty()) {
		return true;
	}

	bool hasMatch = false;
	if(currentFilterProperty < 0 || currentFilterProperty >= propertyCount) {
		hasMatch = matchAnyColumn(numericF, infoF);
	} else {
		const auto propertyType = propertyTypes[currentFilterProperty].filterType;
		if(propertyType == TYPE_LIST_NUMERIC || propertyType == TYPE_LIST_TEXT) {
			// There is no default way of matching a list.
			hasMatch = customF && customF(currentFilterProperty, matcher, numericMatcher);
		} else if(propertyType == TYPE_TEXT) {
			hasMatch = matchText(currentFilterProperty, infoF);
		} else {
			hasMatch = matchNumeric(currentFilterProperty, numericF);
		}
	}

	return inverse ? !hasMatch : hasMatch;
}

bool PropertyFilter::matchText(int property, const InfoFunction& infoF) const {
	if(useWildcard) {
		const auto text = infoF(property);
		return !text.empty() && matchWildcard(wildcard, Text::toLower(text));
	}

	if(useRegex) {
		auto text = infoF(property);
		if(text.size() > maxRegexText) {
			// Matching takes time with the square of the length.
			text.resize(maxRegexText);
		}
		if(text.empty()) {
			return false;
		}

		try {
			return std::regex_search(text, regex);
		} catch(const std::regex_error&) {
			// Too complex for the engine: no match.
			return false;
		}
	}

	return matcher.match(infoF(property));
}

bool PropertyFilter::matchNumeric(int property, const NumericFunction& numericF) const {
	const auto value = numericF(property);
	switch(numComparisonMode) {
	case NOT_EQUAL: return value != numericMatcher;

	// A time value is a point in time: a smaller number is an older age, so the comparison turns around.
	case GREATER_EQUAL: return type == TYPE_TIME ? value <= numericMatcher : value >= numericMatcher;
	case LESS_EQUAL: return type == TYPE_TIME ? value >= numericMatcher : value <= numericMatcher;
	case GREATER: return type == TYPE_TIME ? value < numericMatcher : value > numericMatcher;
	case LESS: return type == TYPE_TIME ? value > numericMatcher : value < numericMatcher;
	case EQUAL:
	default: return value == numericMatcher;
	}
}

void PropertyFilter::setPattern(const std::string& text) noexcept {
	numComparisonMode = LAST;
	auto start = std::string::npos;
	if(!text.empty()) {
		if(text.compare(0, 2, ">=") == 0) {
			numComparisonMode = GREATER_EQUAL;
			start = 2;
		} else if(text.compare(0, 2, "<=") == 0) {
			numComparisonMode = LESS_EQUAL;
			start = 2;
		} else if(text.compare(0, 2, "==") == 0) {
			numComparisonMode = EQUAL;
			start = 2;
		} else if(text.compare(0, 2, "!=") == 0) {
			numComparisonMode = NOT_EQUAL;
			start = 2;
		} else if(text[0] == '<') {
			numComparisonMode = LESS;
			start = 1;
		} else if(text[0] == '>') {
			numComparisonMode = GREATER;
			start = 1;
		} else if(text[0] == '=') {
			numComparisonMode = EQUAL;
			start = 1;
		}
	}

	if(start != std::string::npos) {
		matcher.pattern = text.substr(start);
		usingTypedMethod = true;
	} else {
		matcher.pattern = text;
		usingTypedMethod = false;
	}
}

std::pair<double, bool> PropertyFilter::prepareTime() const noexcept {
	size_t end = std::string::npos;
	long long multiplier = 1;
	bool hasUnit = true;

	// The longer units go first, so that "min" isn't read as "m" and "mbit" isn't read as "b".
	static const struct { const char* unit; long long seconds; } units[] = {
		{ "y", 60LL * 60 * 24 * 365 }, { "m", 60LL * 60 * 24 * 30 }, { "w", 60LL * 60 * 24 * 7 },
		{ "d", 60LL * 60 * 24 }, { "h", 60LL * 60 }, { "min", 60 }, { "s", 1 }
	};

	hasUnit = false;
	for(const auto& u: units) {
		end = findUnit(matcher.pattern, u.unit);
		if(end != std::string::npos) {
			multiplier = u.seconds;
			hasUnit = true;
			break;
		}
	}

	if(end == std::string::npos) {
		end = matcher.pattern.length();
	}

	const auto amount = std::strtoll(matcher.pattern.substr(0, end).c_str(), nullptr, 10);
	const auto seconds = amount * multiplier;
	return { static_cast<double>(seconds > 0 ? static_cast<long long>(GET_TIME()) - seconds : seconds), hasUnit };
}

std::pair<double, bool> PropertyFilter::prepareSize() const noexcept {
	size_t end = std::string::npos;
	double multiplier = 1;

	static const struct { const char* unit; double bytes; } units[] = {
		{ "TiB", 1099511627776.0 }, { "GiB", 1073741824.0 }, { "MiB", 1048576.0 }, { "KiB", 1024.0 },
		{ "TB", 1e12 }, { "GB", 1e9 }, { "MB", 1e6 }, { "KB", 1e3 }
	};

	for(const auto& u: units) {
		end = findUnit(matcher.pattern, u.unit);
		if(end != std::string::npos) {
			multiplier = u.bytes;
			break;
		}
	}

	if(end == std::string::npos) {
		end = matcher.pattern.length();
	}

	return { Util::toDouble(matcher.pattern.substr(0, end)) * multiplier, multiplier > 1 };
}

std::pair<double, bool> PropertyFilter::prepareSpeed() const noexcept {
	size_t end = std::string::npos;
	double multiplier = 1;

	// Speeds are in bytes per second.
	static const struct { const char* unit; double bytes; } units[] = {
		{ "tibit", 1099511627776.0 / 8 }, { "gibit", 1073741824.0 / 8 }, { "mibit", 1048576.0 / 8 }, { "kibit", 1024.0 / 8 },
		{ "tbit", 1e12 / 8 }, { "gbit", 1e9 / 8 }, { "mbit", 1e6 / 8 }, { "kbit", 1e3 / 8 }
	};

	for(const auto& u: units) {
		end = findUnit(matcher.pattern, u.unit);
		if(end != std::string::npos) {
			multiplier = u.bytes;
			break;
		}
	}

	if(end == std::string::npos) {
		end = matcher.pattern.length();
	}

	return { Util::toDouble(matcher.pattern.substr(0, end)) * multiplier, multiplier > 1 };
}

}
}
