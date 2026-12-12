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

#include "stdafx.h"
#include <win32/components/ShareProfileBox.h>

#include <dcpp/share/ShareManager.h>

#include <dwt/widgets/CheckBox.h>
#include <dwt/widgets/Grid.h>
#include <dwt/widgets/GroupBox.h>
#include <dwt/widgets/Tree.h>

#include <win32/components/HoldRedraw.h>

using dwt::Grid;
using dwt::GridInfo;

ShareProfileBox::ShareProfileBox(dwt::Grid* parent, int treeHeight) :
box(nullptr),
inherit(nullptr),
folders(nullptr),
updating(false)
{
	box = parent->addChild(GroupBox::Seed(T_("Shared folders")));

	auto cur = box->addChild(Grid::Seed(2, 1));
	cur->column(0).mode = GridInfo::FILL;
	if(treeHeight > 0) {
		cur->row(1).mode = GridInfo::STATIC;
		cur->row(1).size = treeHeight;
	} else {
		cur->row(1).mode = GridInfo::FILL;
	}
	cur->row(1).align = GridInfo::STRETCH;

	inherit = cur->addChild(CheckBox::Seed(T_("Use the default share on this hub")));

	dwt::Tree::Seed seed;
	seed.checkBoxes = true;
	seed.style |= TVS_HASBUTTONS | TVS_LINESATROOT;
	folders = cur->addChild(seed);
	folders->addColumn(T_("Virtual folder"), 120);
	folders->addColumn(T_("Shared directories"), 240);
	folders->addColumn(T_("Hashed size"), 100, dwt::Column::RIGHT);

	inherit->onClicked([this] {
		if(inherit->getChecked()) {
			fill(std::nullopt);
		}
	});
	folders->onItemChanged([this](const NMTVITEMCHANGE& change) {
		if((change.uChanged & TVIF_STATE) == 0 ||
			((change.uStateOld ^ change.uStateNew) & TVIS_STATEIMAGEMASK) == 0) {
			return;
		}
		handleItemChanged(change.hItem);
	});
}

void ShareProfileBox::setInherited(const tstring& text, const std::optional<std::set<string>>& folders_) {
	inherit->setText(text);
	inherited = folders_;
	if(inherit->getChecked()) {
		fill(std::nullopt);
	}
}

void ShareProfileBox::setProfile(const std::optional<std::set<string>>& profile) {
	inherit->setChecked(!profile);
	fill(profile);
}

std::optional<std::set<string>> ShareProfileBox::getProfile() const {
	if(inherit->getChecked()) {
		return std::nullopt;
	}
	return selected;
}

void ShareProfileBox::fill(const std::optional<std::set<string>>& profile) {
	updating = true;
	HoldRedraw hold { folders };
	folders->clear();
	folderPaths.clear();
	selected.clear();

	auto sm = ShareManager::getInstance();
	// Virtual names are case-insensitive: folders shared as "Movies" and "movies" are one folder.
	std::map<string, std::set<string>, noCaseStringLess> grouped;
	for(const auto& item: sm->getDirectories()) {
		grouped[item.first].insert(item.second);
	}

	// Without a profile of their own, the hubs share what they have anyway: their group's
	// profile, or the folders in the default share.
	const auto& shown = profile ? profile : inherited;
	auto has = [&](const string& path) {
		if(!shown) {
			return sm->isDefaultShare(path);
		}
		return std::any_of(shown->begin(), shown->end(), [&path](const string& allowed) {
			return Util::stricmp(path, allowed) == 0;
		});
	};

	for(const auto& group: grouped) {
		tstring paths;
		int64_t size = 0;
		size_t included = 0;

		for(const auto& path: group.second) {
			if(has(path)) {
				++included;
			}
			if(!paths.empty()) {
				paths += _T("; ");
			}
			paths += Text::toT(path);
			auto pathSize = sm->getShareSize(path);
			if(pathSize > 0) {
				size += pathSize;
			}
		}
		const bool checked = included == group.second.size();

		// A virtual folder is shared on the hub only with all of its folders; say why one that has
		// some of them in the profile isn't.
		auto name = Text::toT(group.first);
		if(!checked && included > 0) {
			name += _T(" ") + str(TF_("(%1% of %2% folders)") % included % group.second.size());
		}
		auto item = folders->insert(name, nullptr);
		folders->setText(item, 1, paths);
		folders->setText(item, 2, Text::toT(Util::formatBytes(size)));
		folderPaths.emplace(item, group.second);
		folders->setChecked(item, checked);
		if(checked) {
			selected.insert(group.second.begin(), group.second.end());
		}
	}

	updating = false;
}

void ShareProfileBox::handleItemChanged(HTREEITEM item) {
	if(updating) {
		return;
	}

	auto paths = folderPaths.find(item);
	if(paths == folderPaths.end()) {
		return;
	}

	if(folders->getChecked(item)) {
		selected.insert(paths->second.begin(), paths->second.end());
	} else {
		for(const auto& path: paths->second) {
			selected.erase(path);
		}
	}
	inherit->setChecked(false);
}
