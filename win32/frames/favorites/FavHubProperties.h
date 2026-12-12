/*
 * Copyright (C) 2001-2025 Jacek Sieka, arnetheduck on gmail point com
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

#ifndef DCPLUSPLUS_WIN32_FAV_HUB_PROPERTIES_H
#define DCPLUSPLUS_WIN32_FAV_HUB_PROPERTIES_H

#include <dcpp/forward.h>
#include <dcpp/util/text/Text.h>

#include <win32/dialog/GridDialog.h>

#include <memory>

class ShareProfileBox;

class FavHubProperties : public GridDialog
{
public:
	FavHubProperties(dwt::Widget* parent, FavoriteHubEntry *_entry);
	virtual ~FavHubProperties();

private:
	TextBoxPtr name;
	TextBoxPtr tabText;
	TextBoxPtr address;
	TextBoxPtr hubDescription;
	TextBoxPtr nick;
	TextBoxPtr password;
	TextBoxPtr description;
	TextBoxPtr email;
	TextBoxPtr userIp;
	TextBoxPtr userIp6;
	ComboBoxPtr encoding;
	ComboBoxPtr showJoins;
	ComboBoxPtr favShowJoins;
	ComboBoxPtr logMainChat;
	ComboBoxPtr allowPrivatePeers;
	ComboBoxPtr userIconSize;
	ComboBoxPtr groups;
	std::unique_ptr<ShareProfileBox> shareProfile;

	FavoriteHubEntry *entry;

	bool handleInitDialog();
	void handleGroups();
	void handleOKClicked();

	void fillGroups();
	/** Without a share profile of its own, the hub shares its group's, or the default share. */
	void updateInheritedShare();
};

#endif // !defined(DCPLUSPLUS_WIN32_FAV_HUB_PROPERTIES_H)
