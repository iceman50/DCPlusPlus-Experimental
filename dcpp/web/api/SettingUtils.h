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

#ifndef DCPLUSPLUS_DCPP_WEB_SETTING_UTILS_H
#define DCPLUSPLUS_DCPP_WEB_SETTING_UTILS_H

#include <dcpp/web/api/ApiSettingItem.h>

namespace dcpp {
namespace web {

namespace SettingUtils {

/** The setting as the API describes it: key, title, type, default, limits and options. */
json serializeDefinition(const ApiSettingItem& item);

std::string typeToStr(ApiSettingItem::Type type);

/**
 * Check a value from a request against the setting's type and limits, and return it in the form it is
 * stored in. Throws JsonException (field = the setting's key) for a value that doesn't fit.
 */
json validateValue(const json& value, const ApiSettingItem& item);

}

}
}

#endif
