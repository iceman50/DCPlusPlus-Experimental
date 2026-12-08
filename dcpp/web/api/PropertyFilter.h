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

#ifndef DCPLUSPLUS_DCPP_WEB_PROPERTY_FILTER_H
#define DCPLUSPLUS_DCPP_WEB_PROPERTY_FILTER_H

#include <dcpp/web/api/Property.h>

#include <atomic>
#include <memory>
#include <regex>
#include <shared_mutex>

namespace dcpp {
namespace web {

typedef uint32_t FilterToken;

/**
 * A filter on the items of a list view: a pattern, a matching method and the property to look at
 * (or any). Patterns for numeric properties can start with a comparison (">=", "<", "==", ...) and
 * end with a unit ("10MiB", "2d", "5mbit"). The filter can be changed while matches are running.
 */
class PropertyFilter {
public:
	/** The numbers are the ones the API uses. */
	enum Method {
		PARTIAL = 0,
		REGEX = 1,
		WILDCARD = 2,
		EXACT = 3,
		METHOD_LAST
	};

	/** The longest regular expression or wildcard accepted: the worst cases grow with it. */
	static constexpr size_t maxRegexLength = 256;
	/** How much of a text a regular expression looks at. */
	static constexpr size_t maxRegexText = 1024;

	typedef std::function<std::string (int)> InfoFunction;
	typedef std::function<double (int)> NumericFunction;
	typedef std::function<bool (int, const StringMatch&, double)> CustomFilterFunction;

	typedef std::shared_ptr<PropertyFilter> Ptr;
	typedef std::vector<Ptr> List;

	/** Keeps the filter from changing while it is used for matching. */
	template<typename FilterT>
	class Matcher {
	public:
		explicit Matcher(const FilterT& filter) : filter(filter) {
			this->filter->cs.lock_shared();
		}

		~Matcher() {
			if(filter) {
				filter->cs.unlock_shared();
			}
		}

		Matcher(Matcher&& rhs) noexcept : filter(rhs.filter) {
			rhs.filter = FilterT();
		}

		Matcher(const Matcher&) = delete;
		Matcher& operator=(const Matcher&) = delete;
		Matcher& operator=(Matcher&&) = delete;

		typedef Matcher<FilterT> MatcherT;
		typedef std::vector<MatcherT> List;

		static bool match(const List& prepared, const NumericFunction& numericF, const InfoFunction& stringF, const CustomFilterFunction& customF) {
			return std::all_of(prepared.begin(), prepared.end(), [&](const MatcherT& m) {
				return m.filter->match(numericF, stringF, customF);
			});
		}

		static bool match(const MatcherT& prepared, const NumericFunction& numericF, const InfoFunction& stringF, const CustomFilterFunction& customF) {
			return prepared.filter->match(numericF, stringF, customF);
		}

	private:
		FilterT filter;
	};

	typedef std::vector<Matcher<PropertyFilter::Ptr>> MatcherList;

	explicit PropertyFilter(const PropertyList& propertyTypes);

	PropertyFilter(const PropertyFilter&) = delete;
	PropertyFilter& operator=(const PropertyFilter&) = delete;

	/**
	 * Set what to match. The property is an index in the property list; anything else matches in all properties.
	 * @throws std::invalid_argument for a regular expression that can't be used
	 */
	void prepare(const std::string& pattern, int method, int property);

	bool empty() const noexcept;
	void clear() noexcept;

	void setInverse(bool value) noexcept;
	bool getInverse() const noexcept { return inverse; }

	FilterToken getId() const noexcept { return id; }

private:
	mutable std::shared_mutex cs;

	bool match(const NumericFunction& numericF, const InfoFunction& infoF, const CustomFilterFunction& customF) const;
	bool matchText(int property, const InfoFunction& infoF) const;
	bool matchNumeric(int property, const NumericFunction& numericF) const;
	bool matchAnyColumn(const NumericFunction& numericF, const InfoFunction& infoF) const;

	void setPattern(const std::string& text) noexcept;
	void prepareTextMatcher(int method);

	std::pair<double, bool> prepareSize() const noexcept;
	std::pair<double, bool> prepareTime() const noexcept;
	std::pair<double, bool> prepareSpeed() const noexcept;

	const FilterToken id;
	const PropertyList propertyTypes;
	const int propertyCount;

	Method defMethod = PARTIAL;
	int currentFilterProperty;
	FilterPropertyType type = TYPE_TEXT;

	/** The pattern as typed (without a comparison prefix), also given to custom matchers. */
	StringMatch matcher;
	/** For REGEX. */
	std::regex regex;
	bool useRegex = false;
	/** For WILDCARD, in lowercase. */
	std::string wildcard;
	bool useWildcard = false;
	double numericMatcher = 0;

	/** Hide matching items instead of showing them. */
	bool inverse = false;
	/** The method was typed into the pattern (">", "==", ...). */
	bool usingTypedMethod = false;

	enum FilterMode {
		EQUAL,
		GREATER_EQUAL,
		LESS_EQUAL,
		GREATER,
		LESS,
		NOT_EQUAL,
		LAST
	};

	FilterMode numComparisonMode = LAST;
};

}
}

#endif
