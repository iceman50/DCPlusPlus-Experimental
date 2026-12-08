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
#include <dcpp/web/api/SettingUtils.h>

namespace dcpp {
namespace web {
namespace SettingUtils {

std::string typeToStr(ApiSettingItem::Type type) {
	switch(type) {
	case ApiSettingItem::TYPE_BOOLEAN: return "boolean";
	case ApiSettingItem::TYPE_NUMBER: return "number";
	case ApiSettingItem::TYPE_STRING: return "string";
	case ApiSettingItem::TYPE_TEXT: return "text";
	case ApiSettingItem::TYPE_URL: return "url";
	case ApiSettingItem::TYPE_PASSWORD: return "password";
	case ApiSettingItem::TYPE_EMAIL: return "email";
	case ApiSettingItem::TYPE_FILE_PATH: return "file_path";
	case ApiSettingItem::TYPE_EXISTING_FILE_PATH: return "existing_file_path";
	case ApiSettingItem::TYPE_DIRECTORY_PATH: return "directory_path";
	case ApiSettingItem::TYPE_LIST: return "list";
	case ApiSettingItem::TYPE_STRUCT: return "struct";
	case ApiSettingItem::TYPE_HUB_URL: return "hub_url";
	case ApiSettingItem::TYPE_HINTED_USER: return "hinted_user";
	case ApiSettingItem::TYPE_LAST: break;
	}
	return std::string();
}

json serializeDefinition(const ApiSettingItem& item) {
	json ret = {
		{ "key", item.name },
		{ "title", item.title },
		{ "type", typeToStr(item.type) },
		{ "default_value", item.getDefaultValue() },
	};

	if(!item.help.empty()) {
		ret["help"] = item.help;
	}

	if(item.optional) {
		ret["optional"] = true;
	}

	for(const auto& opt: item.enumOptions) {
		ret["options"].push_back({ { "id", opt.id }, { "name", opt.text } });
	}

	if(item.type == ApiSettingItem::TYPE_NUMBER) {
		ret["min"] = item.minMax.min;
		if(item.minMax.max != std::numeric_limits<int>::max()) {
			ret["max"] = item.minMax.max;
		}
	}

	if(item.type == ApiSettingItem::TYPE_LIST) {
		ret["item_type"] = typeToStr(item.itemType);
		if(item.itemType == ApiSettingItem::TYPE_STRUCT) {
			for(const auto* field: item.listFields) {
				ret["definitions"].push_back(serializeDefinition(*field));
			}
		}
	}

	return ret;
}

namespace {

bool isListCompatible(ApiSettingItem::Type type) {
	return type == ApiSettingItem::TYPE_NUMBER || ApiSettingItem::isString(type);
}

json convertSimple(const json& value, const std::string& key, ApiSettingItem::Type type, bool optional, const ApiSettingItem::MinMax& minMax) {
	if(type == ApiSettingItem::TYPE_NUMBER) {
		auto num = JsonUtil::parseValue<int>(key, value, optional);
		JsonUtil::validateRange(key, num, minMax.min, minMax.max);
		return num;
	}

	return JsonUtil::parseValue<std::string>(key, value, optional);
}

json convertValue(const json& value, const ApiSettingItem& item);

json validateObject(const std::vector<const ApiSettingItem*>& fields, const json& value) {
	// Unknown properties are ignored, missing ones get their default.
	auto ret = json::object();
	for(const auto* field: fields) {
		auto i = value.find(field->name);
		ret[field->name] = i == value.end() ? convertValue(field->getDefaultValue(), *field) : convertValue(*i, *field);
	}
	return ret;
}

json convertValue(const json& value, const ApiSettingItem& item) {
	if(isListCompatible(item.type)) {
		return convertSimple(value, item.name, item.type, item.optional, item.minMax);
	}

	if(item.type == ApiSettingItem::TYPE_BOOLEAN) {
		return JsonUtil::parseValue<bool>(item.name, value, item.optional);
	}

	if(item.type == ApiSettingItem::TYPE_LIST) {
		const auto items = JsonUtil::parseValue<json::array_t>(item.name, value, item.optional);
		auto ret = json::array();
		if(item.itemType == ApiSettingItem::TYPE_STRUCT) {
			for(const auto& o: items) {
				if(!o.is_object()) {
					JsonUtil::throwError(item.name, JsonException::ERROR_INVALID, "List items must be objects");
				}
				ret.push_back(validateObject(item.listFields, o));
			}
		} else if(isListCompatible(item.itemType)) {
			for(const auto& e: items) {
				ret.push_back(convertSimple(e, item.name, item.itemType, false, item.minMax));
			}
		} else {
			JsonUtil::throwError(item.name, JsonException::ERROR_INVALID, "type " + typeToStr(item.itemType) + " is not supported for list items");
		}
		return ret;
	}

	JsonUtil::throwError(item.name, JsonException::ERROR_INVALID, "type " + typeToStr(item.type) + " is not supported here");
}

void validateEnum(const json& value, const ApiSettingItem& item) {
	if(!ApiSettingItem::enumOptionsAllowed(item.type, item.itemType)) {
		JsonUtil::throwError(item.name, JsonException::ERROR_INVALID, "options not supported for type " + typeToStr(item.type));
	}

	const auto has = [&](const json& id) {
		for(const auto& o: item.enumOptions) {
			if(o.id == id) {
				return true;
			}
		}
		return false;
	};

	if(item.type == ApiSettingItem::TYPE_LIST) {
		for(const auto& id: value) {
			if(!has(id)) {
				JsonUtil::throwError(item.name, JsonException::ERROR_INVALID, "All values can't be found from enum options");
			}
		}
	} else if(!has(value)) {
		JsonUtil::throwError(item.name, JsonException::ERROR_INVALID, "Value is not one of the enum options");
	}
}

}

json validateValue(const json& value, const ApiSettingItem& item) {
	auto converted = convertValue(value, item);
	if(!item.enumOptions.empty()) {
		validateEnum(converted, item);
	}
	return converted;
}

}
}
}
