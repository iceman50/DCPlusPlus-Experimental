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

#include "stdinc.h"
#include <dcpp/web/api/ApiSettingItem.h>

namespace dcpp {
namespace web {

json JsonSettingItem::getValue() const {
	std::lock_guard<std::mutex> l(mutex);
	return value.is_null() ? defaultValue : value;
}

json JsonSettingItem::getDefaultValue() const {
	std::lock_guard<std::mutex> l(mutex);
	return defaultValue;
}

void JsonSettingItem::setValue(const json& v) {
	std::lock_guard<std::mutex> l(mutex);
	if(v.is_null() || v == defaultValue) {
		value = nullptr;
	} else {
		value = v;
	}
}

void JsonSettingItem::setDefaultValue(const json& v) {
	std::lock_guard<std::mutex> l(mutex);
	defaultValue = v;
}

void JsonSettingItem::unset() {
	std::lock_guard<std::mutex> l(mutex);
	value = nullptr;
}

bool JsonSettingItem::isDefault() const {
	std::lock_guard<std::mutex> l(mutex);
	return value.is_null();
}

int JsonSettingItem::num() const {
	return getValue().get<int>();
}

uint64_t JsonSettingItem::uint64() const {
	return getValue().get<uint64_t>();
}

std::string JsonSettingItem::str() const {
	const auto v = getValue();
	return v.is_string() ? v.get<std::string>() : std::string();
}

bool JsonSettingItem::boolean() const {
	return getValue().get<bool>();
}

std::vector<std::string> JsonSettingItem::strList() const {
	return getValue().get<std::vector<std::string>>();
}

}
}
