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

#ifndef DCPLUSPLUS_DCPP_WEB_PROPERTY_H
#define DCPLUSPLUS_DCPP_WEB_PROPERTY_H

#include <dcpp/util/text/StringMatch.h>
#include <dcpp/web/api/Json.h>

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

/** How a property goes into JSON. */
enum SerializationMethod {
	SERIALIZE_TEXT,
	SERIALIZE_NUMERIC,
	SERIALIZE_BOOL,
	SERIALIZE_CUSTOM
};

/** What kind of value a property holds, which decides how a filter pattern is read for it. */
enum FilterPropertyType {
	TYPE_TEXT,
	TYPE_SIZE,
	TYPE_TIME,
	TYPE_SPEED,
	TYPE_NUMERIC_OTHER,
	TYPE_IMAGE,
	TYPE_LIST_NUMERIC,
	TYPE_LIST_TEXT,
};

enum SortMethod {
	SORT_TEXT,
	SORT_NUMERIC,
	SORT_CUSTOM,
	SORT_NONE
};

struct Property {
	const int id;
	const std::string name;
	const FilterPropertyType filterType;
	const SerializationMethod serializationMethod;
	const SortMethod sortMethod;
};

typedef std::vector<Property> PropertyList;
typedef std::set<int> PropertyIdSet;

/** The ids of all the properties. */
inline PropertyIdSet toPropertyIdSet(const PropertyList& properties) {
	PropertyIdSet ret;
	for(const auto& p: properties) {
		ret.insert(p.id);
	}
	return ret;
}

/** The id of the property with the name, or -1. */
inline int findPropertyByName(const std::string& name, const PropertyList& properties) {
	auto p = std::find_if(properties.begin(), properties.end(), [&](const Property& property) { return property.name == name; });
	return p == properties.end() ? -1 : p->id;
}

/**
 * Tells the list views how to read the properties of one kind of item. An item type is a pointer
 * (usually a shared_ptr) to an object with getToken(), which gives the item's id in the API.
 */
template<class T>
struct PropertyItemHandler {
	typedef std::vector<T> ItemList;
	typedef std::function<json (const T&, int)> CustomPropertySerializer;
	typedef std::function<bool (const T&, int, const StringMatch&, double)> CustomFilterFunction;

	typedef std::function<int (const T&, const T&, int)> SorterFunction;
	typedef std::function<std::string (const T&, int)> StringFunction;
	typedef std::function<double (const T&, int)> NumberFunction;
	typedef std::function<ItemList ()> ItemListFunction;

	PropertyItemHandler(const PropertyList& properties, StringFunction stringF, NumberFunction numberF,
		SorterFunction sorterF, CustomPropertySerializer jsonF, CustomFilterFunction filterF = nullptr) :
		properties(properties), stringF(std::move(stringF)), numberF(std::move(numberF)),
		customSorterF(std::move(sorterF)), jsonF(std::move(jsonF)), customFilterF(std::move(filterF)) { }

	const PropertyList& properties;
	/** The text value of a property. */
	const StringFunction stringF;
	/** The numeric value of a property. */
	const NumberFunction numberF;
	/** Compares two items by a property that has SORT_CUSTOM. */
	const SorterFunction customSorterF;
	/** The JSON of a property that has SERIALIZE_CUSTOM. */
	const CustomPropertySerializer jsonF;
	/** Whether the item matches the filter, for list properties. */
	const CustomFilterFunction customFilterF;
};

}
}

#endif
