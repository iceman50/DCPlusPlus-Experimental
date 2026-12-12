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

#ifndef DCPLUSPLUS_WIN32_SHARE_PROFILE_BOX_H
#define DCPLUSPLUS_WIN32_SHARE_PROFILE_BOX_H

#include <map>
#include <optional>
#include <set>

#include <dcpp/core/header/typedefs.h>

#include <win32/forward.h>

/** The "Shared folders" box of the favorite hub and favorite hub group dialogs. Its check box
 * keeps the share the hubs have anyway (their group's share profile, or the default share); the
 * tree of the shared virtual folders makes a share profile of their own. A virtual folder is
 * shared only with all of its folders, so its check box stands for all of them. */
class ShareProfileBox {
public:
	/** Add the box to the grid, with a tree `treeHeight` pixels high. */
	ShareProfileBox(dwt::Grid* parent, int treeHeight);

	GroupBoxPtr getBox() const { return box; }

	/** What the check box keeps: its text, and the folders of the share profile the hubs have
	 * anyway, or nullopt for the default share. Shown at once while the check box is checked. */
	void setInherited(const tstring& text, const std::optional<std::set<string>>& folders);
	/** Show a share profile, or (nullopt) the share the hubs have anyway. */
	void setProfile(const std::optional<std::set<string>>& profile);
	/** The share profile chosen, or nullopt to keep the share the hubs have anyway. */
	std::optional<std::set<string>> getProfile() const;

private:
	GroupBoxPtr box;
	CheckBoxPtr inherit;
	dwt::TreePtr folders;

	/** The folders each virtual folder of the tree stands for. */
	std::map<HTREEITEM, std::set<string>> folderPaths;
	/** The folders of the checked virtual folders. */
	std::set<string> selected;
	std::optional<std::set<string>> inherited;
	bool updating;

	/** List the share's virtual folders, checked when the profile (or, for none, the inherited
	 * share) has all of their folders. */
	void fill(const std::optional<std::set<string>>& profile);
	void handleItemChanged(HTREEITEM item);
};

#endif
