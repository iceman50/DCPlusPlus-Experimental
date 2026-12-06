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

#ifndef DCPLUSPLUS_DCPP_WEB_API_SETTING_ITEM_H
#define DCPLUSPLUS_DCPP_WEB_API_SETTING_ITEM_H

#include <dcpp/web/api/Json.h>

#include <limits>
#include <memory>
#include <mutex>
#include <vector>

namespace dcpp {
namespace web {

/**
 * One setting as the settings API shows it: a key, a type, a title, limits and a value. The value
 * is JSON whatever the type; see SettingUtils for how requests are checked against the type.
 */
class ApiSettingItem {
public:
	enum Type {
		TYPE_NUMBER,
		TYPE_BOOLEAN,

		TYPE_STRING,
		TYPE_TEXT,
		TYPE_PASSWORD,
		TYPE_EMAIL,
		TYPE_URL,

		TYPE_EXISTING_FILE_PATH,
		TYPE_FILE_PATH,
		TYPE_DIRECTORY_PATH,

		TYPE_LIST,
		TYPE_STRUCT,
		TYPE_HINTED_USER,
		TYPE_HUB_URL,
		TYPE_LAST
	};

	struct MinMax {
		int min = 0;
		int max = std::numeric_limits<int>::max();
	};

	struct EnumOption {
		json id;
		std::string text;
	};

	ApiSettingItem(const std::string& name, Type type, const std::string& title, Type itemType = TYPE_LAST) :
		name(name), type(type), itemType(itemType), title(title) { }
	virtual ~ApiSettingItem() { }

	ApiSettingItem(const ApiSettingItem&) = delete;
	ApiSettingItem& operator=(const ApiSettingItem&) = delete;

	const std::string name;
	const Type type;
	/** For a list: the type of its items. */
	const Type itemType;

	std::string title;
	std::string help;
	bool optional = false;
	MinMax minMax;
	std::vector<EnumOption> enumOptions;
	/** For a list of structs: the fields of each. */
	std::vector<const ApiSettingItem*> listFields;

	virtual json getValue() const = 0;
	virtual json getDefaultValue() const = 0;
	/** The value is already checked against the type. A value equal to the default clears the setting. */
	virtual void setValue(const json& value) = 0;
	virtual void setDefaultValue(const json& value) = 0;
	/** Go back to the default. */
	virtual void unset() = 0;

	/** For settings that can pick their own value: whether it is doing so (or would if forced). */
	virtual bool usingAutoValue(bool force) const { (void)force; return false; }
	virtual json getAutoValue() const { return getValue(); }

	static bool isString(Type type) noexcept {
		return type == TYPE_STRING || type == TYPE_TEXT || type == TYPE_URL || type == TYPE_EMAIL ||
			type == TYPE_PASSWORD || type == TYPE_FILE_PATH || type == TYPE_EXISTING_FILE_PATH ||
			type == TYPE_DIRECTORY_PATH || type == TYPE_HUB_URL;
	}

	static bool enumOptionsAllowed(Type type, Type itemType) noexcept {
		return type == TYPE_STRING || type == TYPE_NUMBER || (type == TYPE_LIST && (itemType == TYPE_STRING || itemType == TYPE_NUMBER));
	}
};

/** A setting kept as JSON in this process; the web server's own settings are made of these. */
class JsonSettingItem : public ApiSettingItem {
public:
	JsonSettingItem(const std::string& name, Type type, const std::string& title, const json& defaultValue, Type itemType = TYPE_LAST) :
		ApiSettingItem(name, type, title, itemType), defaultValue(defaultValue) { }

	json getValue() const override;
	json getDefaultValue() const override;
	void setValue(const json& v) override;
	void setDefaultValue(const json& v) override;
	void unset() override;

	/** True when the setting has its default value. */
	bool isDefault() const;

	int num() const;
	uint64_t uint64() const;
	std::string str() const;
	bool boolean() const;
	std::vector<std::string> strList() const;

private:
	mutable std::mutex mutex;
	json value;
	json defaultValue;
};

}
}

#endif
