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

#ifndef DCPLUSPLUS_DCPP_WEB_SERIALIZER_H
#define DCPLUSPLUS_DCPP_WEB_SERIALIZER_H

#include <dcpp/web/api/Json.h>
#include <dcpp/web/api/Property.h>

#include <iterator>
#include <stdexcept>

namespace dcpp {
namespace web {

/** Helpers that turn lists and items into JSON. */
struct Serializer {
	template<class IterT, class FuncT>
	static json serializeRange(IterT begin, IterT end, const FuncT& f) {
		auto ret = json::array();
		for(auto i = begin; i != end; ++i) {
			ret.push_back(f(*i));
		}
		return ret;
	}

	template<class ContainerT, class FuncT>
	static json serializeList(const ContainerT& list, const FuncT& f) {
		return serializeRange(std::begin(list), std::end(list), f);
	}

	/**
	 * The last count items in the order of the list (all of them with a count of 0).
	 * @throws RequestException for a negative count
	 */
	template<class ContainerT, class FuncT>
	static json serializeFromEnd(int count, const ContainerT& list, const FuncT& f) {
		if(count < 0) {
			throw RequestException(status::bad_request, "Invalid range");
		}

		const auto size = static_cast<int>(std::distance(std::begin(list), std::end(list)));
		auto begin = std::begin(list);
		if(count > 0 && size > count) {
			std::advance(begin, size - count);
		}

		return serializeRange(begin, std::end(list), f);
	}

	/**
	 * Up to count items from a position.
	 * @throws RequestException when the position is past the end of a list that isn't empty, or the count isn't positive
	 */
	template<class ContainerT, class FuncT>
	static json serializeFromPosition(int start, int count, const ContainerT& list, const FuncT& f) {
		const auto size = static_cast<int>(std::distance(std::begin(list), std::end(list)));
		if(size == 0) {
			return json::array();
		}

		if(start < 0 || start >= size || count <= 0) {
			throw RequestException(status::bad_request, "Invalid range");
		}

		auto begin = std::begin(list);
		std::advance(begin, start);
		auto end = begin;
		std::advance(end, std::min(size - start, count));
		return serializeRange(begin, end, f);
	}

	/** The properties of an item, by name; not the id. */
	template<class T>
	static json serializeProperties(const T& item, const PropertyItemHandler<T>& handler, const PropertyIdSet& ids) {
		json j = json::object();
		for(auto id: ids) {
			const auto& prop = handler.properties[id];
			switch(prop.serializationMethod) {
			case SERIALIZE_NUMERIC: j[prop.name] = handler.numberF(item, id); break;
			case SERIALIZE_TEXT: j[prop.name] = handler.stringF(item, id); break;
			case SERIALIZE_BOOL: j[prop.name] = handler.numberF(item, id) != 0; break;
			case SERIALIZE_CUSTOM: j[prop.name] = handler.jsonF(item, id); break;
			}
		}
		return j;
	}

	/** An item with its id and the given properties. */
	template<class T>
	static json serializePartialItem(const T& item, const PropertyItemHandler<T>& handler, const PropertyIdSet& ids) {
		auto j = serializeProperties(item, handler, ids);
		j["id"] = item->getToken();
		return j;
	}

	/** An item with its id and all properties. */
	template<class T>
	static json serializeItem(const T& item, const PropertyItemHandler<T>& handler) {
		return serializePartialItem(item, handler, toPropertyIdSet(handler.properties));
	}

	template<class T, class ContainerT>
	static json serializeItemList(const PropertyItemHandler<T>& handler, const ContainerT& items) {
		return serializeRange(std::begin(items), std::end(items), [&handler](const T& item) {
			return serializeItem(item, handler);
		});
	}
};

}
}

#endif
