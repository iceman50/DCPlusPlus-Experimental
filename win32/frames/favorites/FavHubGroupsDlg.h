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

#ifndef DCPLUSPLUS_WIN32_FAVHUBGROUPSDLG_H
#define DCPLUSPLUS_WIN32_FAVHUBGROUPSDLG_H

#include <dcpp/core/header/typedefs.h>
#include <dcpp/favorites/FavHubGroup.h>
#include <dcpp/core/classes/FastAlloc.h>
#include <dcpp/favorites/HubEntry.h>
#include <dcpp/settings/HubSettings.h>

#include <map>
#include <memory>
#include <optional>
#include <set>

#include <dwt/widgets/ModalDialog.h>

#include <win32/forward.h>

class ShareProfileBox;

class FavHubGroupsDlg : public dwt::ModalDialog
{
public:
	/// @param parentEntry_ entry currently being edited, to make sure we don't delete it
	FavHubGroupsDlg(dwt::Widget* parent, FavoriteHubEntry* parentEntry_ = 0);
	virtual ~FavHubGroupsDlg();

	int run();

private:
	enum {
		COLUMN_NAME,
		COLUMN_LAST
	};

	class GroupInfo {
	public:
		GroupInfo(const FavHubGroup& group_);

		const tstring& getText(int col) const;

		static int compareItems(const GroupInfo* a, const GroupInfo* b, int col);

		const FavHubGroup group;

	private:
		tstring columns[COLUMN_LAST];
	};

	struct GroupCollector {
		void operator()(const GroupInfo* group) {
			groups.insert(group->group);
		}
		FavHubGroups groups;
	};

	GridPtr grid;

	typedef TypedTable<const GroupInfo> Groups;
	Groups* groups;

	ButtonPtr update;
	ButtonPtr remove;
	GroupBoxPtr properties;
	TextBoxPtr edit;
	TextBoxPtr nick;
	TextBoxPtr description;
	TextBoxPtr email;
	TextBoxPtr userIp;
	TextBoxPtr userIp6;
	ComboBoxPtr showJoins;
	ComboBoxPtr favShowJoins;
	ComboBoxPtr logMainChat;
	ComboBoxPtr allowPrivatePeers;
	std::unique_ptr<ShareProfileBox> shareProfile;

	FavoriteHubEntry* parentEntry;
	/** The share profile each favorite hub had when the dialog opened (nullopt: the default share),
	 * to stop the uploads of the hubs whose share the dialog changes. */
	std::map<const FavoriteHubEntry*, std::optional<std::set<string>>> initialProfiles;

	bool handleInitDialog();
	bool handleKeyDown(int c);
	void handleSelectionChanged();
	void handleAdd();
	void handleUpdate();
	void handleRemove();
	void handleClose();

	void add(const FavHubGroup& group, bool ensureVisible = true);
	void add(const tstring& name, FavHubGroupSettings&& settings);
	FavHubGroupSettings getSettings() const;
	static std::optional<std::set<string>> getShareProfile(const FavoriteHubEntry& entry);
	bool addable(const tstring& name, int ignore = -1);
	void removeGroup(const GroupInfo* group);

	void layout();
};

#endif
