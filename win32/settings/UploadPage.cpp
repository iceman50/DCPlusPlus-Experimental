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

#include "stdafx.h"
#include <dcpp/util/Util.h>
#include <win32/util/ControlSeeds.h>
#include <win32/components/TableLayout.h>

#include <win32/resource.h>

#include <win32/settings/UploadPage.h>

#include <dwt/widgets/FolderDialog.h>
#include <dwt/widgets/Grid.h>
#include <dwt/widgets/Label.h>
#include <dwt/widgets/MessageBox.h>
#include <dwt/widgets/Spinner.h>

#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/core/header/format.h>
#include <dcpp/core/io/File.h>
#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/core/version.h>
#include <win32/dialog/ParamDlg.h>
#include <win32/dialog/HashProgressDlg.h>

using dwt::FolderDialog;
using dwt::Grid;
using dwt::GridInfo;
using dwt::Label;
using dwt::Spinner;

static const TableLayout::ColumnInfo columns[] = {
	{ N_("Virtual name"), 100, false },
	{ N_("Directory"), 100, false },
	{ N_("Size"), 100, true }
};

UploadPage::UploadPage(dwt::Widget* parent) :
PropPage(parent, 2, 1),
directories(0),
total(0),
rename(0),
remove(0),
updatingChecks(false)
{
	setHelpId(IDH_UPLOADPAGE);

	grid->column(0).mode = GridInfo::FILL;
	grid->row(0).mode = GridInfo::FILL;
	grid->row(0).align = GridInfo::STRETCH;

	{
		auto group = grid->addChild(GroupBox::Seed(T_("Shared directories")));
		group->setHelpId(IDH_SETTINGS_UPLOAD_DIRECTORIES);

		auto cur = group->addChild(Grid::Seed(4, 1));
		cur->column(0).mode = GridInfo::FILL;
		cur->row(0).mode = GridInfo::FILL;
		cur->row(0).align = GridInfo::STRETCH;
		cur->setSpacing(6);

		Table::Seed seed = ControlSeeds::Dialog::table;
		seed.exStyle |= WS_EX_ACCEPTFILES;
		// Checked folders make the default share.
		seed.lvStyle |= LVS_EX_CHECKBOXES;
		directories = cur->addChild(seed);

		{
			GridPtr row = cur->addChild(Grid::Seed(1, 5));
			row->column(1).mode = GridInfo::FILL;

			row->addChild(Label::Seed(T_("Total size:")));
			total = row->addChild(Label::Seed(Text::toT(Util::formatBytes(ShareManager::getInstance()->getShareSize()))));

			row->addChild(Button::Seed(T_("&Add folder")))->onClicked([this] { handleAddClicked(); });

			rename = row->addChild(Button::Seed(T_("Re&name")));
			rename->onClicked([this] { handleRenameClicked(); });

			remove = row->addChild(Button::Seed(T_("&Remove")));
			remove->onClicked([this] { handleRemoveClicked(); });
		}

		cur->addChild(Label::Seed(T_("Checked folders are shared on hubs that have no share profile")))->setHelpId(IDH_SETTINGS_UPLOAD_DEFAULT_SHARE);
		cur->addChild(Label::Seed(T_("Note; Files appear in the share only after they've been hashed!")));

	}

	{
		GridPtr cur = grid->addChild(Grid::Seed(3, 3));
		cur->column(0).mode = GridInfo::FILL;
		cur->column(0).align = GridInfo::BOTTOM_RIGHT;
		cur->column(1).size = 40;
		cur->column(1).mode = GridInfo::STATIC;

		cur->addChild(Label::Seed(T_("Upload slots")))->setHelpId(IDH_SETTINGS_UPLOAD_SLOTS);

		TextBoxPtr box = cur->addChild(ControlSeeds::Dialog::intTextBox);
		items.emplace_back(box, SettingsManager::SLOTS_PRIMARY, PropPage::T_INT_WITH_SPIN);
		box->setHelpId(IDH_SETTINGS_UPLOAD_SLOTS);

		auto spin = cur->addChild(Spinner::Seed(1, UD_MAXVAL, box));
		cur->setWidget(spin);
		spin->setHelpId(IDH_SETTINGS_UPLOAD_SLOTS);

		cur->addChild(Label::Seed(tstring()));

		cur->addChild(Label::Seed(T_("Automatically open an extra slot if speed is below (0 = disable)")))->setHelpId(IDH_SETTINGS_UPLOAD_MIN_UPLOAD_SPEED);

		box = cur->addChild(ControlSeeds::Dialog::intTextBox);
		items.emplace_back(box, SettingsManager::MIN_UPLOAD_SPEED, PropPage::T_INT_WITH_SPIN);
		box->setHelpId(IDH_SETTINGS_UPLOAD_MIN_UPLOAD_SPEED);

		spin = cur->addChild(Spinner::Seed(0, UD_MAXVAL, box));
		cur->setWidget(spin);
		spin->setHelpId(IDH_SETTINGS_UPLOAD_MIN_UPLOAD_SPEED);

		cur->addChild(Label::Seed(T_("KiB/s")))->setHelpId(IDH_SETTINGS_UPLOAD_MIN_UPLOAD_SPEED);

		cur->addChild(Label::Seed(T_("Max extra upload slots")))->setHelpId(IDH_SETTINGS_MAX_EXTRA_UPLOAD_SLOTS);

		box = cur->addChild(ControlSeeds::Dialog::intTextBox);
		items.emplace_back(box, SettingsManager::MAX_EXTRA_SLOTS, PropPage::T_INT_WITH_SPIN);
		box->setHelpId(IDH_SETTINGS_MAX_EXTRA_UPLOAD_SLOTS);

		spin = cur->addChild(Spinner::Seed(1, UD_MAXVAL, box));
		cur->setWidget(spin);
		spin->setHelpId(IDH_SETTINGS_MAX_EXTRA_UPLOAD_SLOTS);

		cur->addChild(Label::Seed(tstring()));
	}

	PropPage::read(items);

	TableLayout::makeColumns(directories, columns, 3);

	fillList();
	watchScans();

	handleSelectionChanged();

	directories->onDblClicked([this] { handleDoubleClick(); });
	directories->onKeyDown([this](int c) { return handleKeyDown(c); });
	directories->onSelectionChanged([this] { handleSelectionChanged(); });
	directories->onItemChanged([this](const NMLISTVIEW& item) { handleItemChanged(item); });
	directories->onDragDrop([this] (const TStringList &files, dwt::Point) { handleDragDrop(files); });
}

UploadPage::~UploadPage() {
}

void UploadPage::layout() {
	PropPage::layout();

	directories->setColumnWidth(1, directories->getWindowSize().x - 220);
}

void UploadPage::write()
{
	PropPage::write(items);

	if(SETTING(SLOTS) < 1) {
		SettingsManager::getInstance()->set(SettingsManager::SLOTS, 1);
	}
}

void UploadPage::handleDoubleClick() {
	if(directories->hasSelected()) {
		handleRenameClicked();
	} else {
		handleAddClicked();
	}
}

bool UploadPage::handleKeyDown(int c) {
	switch(c) {
	case VK_INSERT:
		handleAddClicked();
		return true;
	case VK_DELETE:
		handleRemoveClicked();
		return true;
	}
	return false;
}

void UploadPage::handleSelectionChanged() {
	bool enable = directories->hasSelected();
	rename->setEnabled(enable);
	remove->setEnabled(enable);
}

void UploadPage::handleItemChanged(const NMLISTVIEW& item) {
	// Only a check box the user clicked: its state image changes from one check state to the other.
	if(updatingChecks || item.iItem < 0 || (item.uChanged & LVIF_STATE) == 0 ||
		((item.uOldState ^ item.uNewState) & LVIS_STATEIMAGEMASK) == 0 ||
		(item.uOldState & LVIS_STATEIMAGEMASK) == 0 || (item.uNewState & LVIS_STATEIMAGEMASK) == 0)
	{
		return;
	}

	auto row = getDirectoryRow(item.iItem);
	if(!row) {
		return;
	}

	const bool share = directories->isChecked(item.iItem);
	const auto changed = ShareManager::getInstance()->setDefaultShare(row->virtualPath, share);
	// The folders of the virtual name change together.
	refreshDefaultShare();
	if(changed.empty()) {
		return;
	}

	if(!share) {
		// Uploads that started from the folders stop on the hubs that no longer share them.
		ConnectionManager::getInstance()->disconnectUploads([](const string& hubUrl) {
			return !ShareManager::getInstance()->hasCustomShare(hubUrl);
		});
	}
	ClientManager::getInstance()->infoUpdated();
}

void UploadPage::handleDragDrop(const TStringList& files) {
	for(auto& i: files)
		if(File::isDirectory(Text::fromT(i)))
			addDirectory(i);
}

void UploadPage::handleAddClicked() {
	tstring target = Text::toT(SETTING(LAST_SHARED_FOLDER));
	if(FolderDialog(this).setInitialSelection(CSIDL_PERSONAL).open(target)) {
		addDirectory(target);
		HashProgressDlg(this, true).run();
	}
}

void UploadPage::handleRenameClicked() {
	bool setDirty = false;

	int i = -1;
	while((i = directories->getNext(i, LVNI_SELECTED)) != -1) {
		auto row = getDirectoryRow(i);
		if(!row) {
			continue;
		}
		tstring vName = Text::toT(row->virtualPath);
		try {
			ParamDlg dlg(this, T_("Virtual name"), T_("Name under which the others see the directory"), vName);
			if(dlg.run() == IDOK) {
				tstring line = dlg.getValue();
				if (Util::stricmp(vName, line) != 0) {
					auto sm = ShareManager::getInstance();
					const auto folders = getVirtualFolders(sm->validateVirtual(Text::fromT(line)), row->realPath);
					const auto hubs = FavoriteManager::getInstance()->getShareProfilesWith(folders);
					const auto groups = FavoriteManager::getInstance()->getGroupShareProfilesWith(folders);
					sm->renameDirectory(row->realPath, Text::fromT(line));
					offerProfileShare(Text::fromT(line), row->realPath, hubs, groups);
					directories->setText(i, 0, line);
					row->virtualPath = Text::fromT(line);
					directories->setText(i, 2, sizeText(row->realPath));
					// Joining a virtual name can take it, or the folder, out of the default share.
					refreshDefaultShare();
					watchScans();

					setDirty = true;
				} else {
					dwt::MessageBox(this).show(T_("New virtual name matches old name, skipping..."), _T(APPNAME) _T(" ") _T(VERSIONSTRING),
						dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONINFORMATION);
				}
			}
		} catch(const ShareException& e) {
			dwt::MessageBox(this).show(Text::toT(e.getError()), _T(APPNAME) _T(" ") _T(VERSIONSTRING),
				dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONSTOP);
		}
	}

	if(setDirty)
		ShareManager::getInstance()->setDirty();
}

void UploadPage::handleRemoveClicked() {
	int i;
	while((i = directories->getNext(-1, LVNI_SELECTED)) != -1) {
		auto row = getDirectoryRow(i);
		if(row) {
			ShareManager::getInstance()->removeDirectory(row->realPath);
		}
		directories->erase(i);
		refreshTotalSize();
	}
	// Folders merged under the same virtual name are rescanned in the background.
	refreshSizes();
	watchScans();
}

void UploadPage::addRow(const string& virtualPath, const string& realPath) {
	TStringList row;
	row.push_back(Text::toT(virtualPath));
	row.push_back(Text::toT(realPath));
	row.push_back(sizeText(realPath));
	auto data = std::make_unique<DirectoryRow>(DirectoryRow { virtualPath, realPath });
	updatingChecks = true;
	const auto index = directories->insert(row, reinterpret_cast<LPARAM>(data.get()));
	if(index >= 0) {
		directories->setChecked(index, ShareManager::getInstance()->isDefaultShare(realPath));
	}
	updatingChecks = false;
	directoryRows.push_back(std::move(data));
}

UploadPage::DirectoryRow* UploadPage::getDirectoryRow(int row) {
	return reinterpret_cast<DirectoryRow*>(directories->getData(row));
}

void UploadPage::fillList() {
	for(auto& i: ShareManager::getInstance()->getDirectories())
		addRow(i.first, i.second);
}

void UploadPage::refreshTotalSize() {
	total->setText(Text::toT(Util::formatBytes(ShareManager::getInstance()->getShareSize())));
}

void UploadPage::refreshDefaultShare() {
	updatingChecks = true;
	for(int i = 0, n = static_cast<int>(directories->size()); i < n; ++i) {
		if(auto row = getDirectoryRow(i)) {
			const bool share = ShareManager::getInstance()->isDefaultShare(row->realPath);
			if(directories->isChecked(i) != share) {
				directories->setChecked(i, share);
			}
		}
	}
	updatingChecks = false;
}

tstring UploadPage::sizeText(const string& realPath) const {
	auto sm = ShareManager::getInstance();
	return sm->isDirectoryPending(realPath) ? T_("Scanning...") : Text::toT(Util::formatBytes(sm->getShareSize(realPath)));
}

void UploadPage::refreshSizes() {
	for(int i = 0, n = static_cast<int>(directories->size()); i < n; ++i) {
		if(auto row = getDirectoryRow(i)) {
			directories->setText(i, 2, sizeText(row->realPath));
		}
	}
	refreshTotalSize();
}

void UploadPage::watchScans() {
	// Added folders are scanned in the background; show their sizes once they're known.
	if(!ShareManager::getInstance()->hasPendingDirectories()) {
		return;
	}
	setTimer([this] {
		refreshSizes();
		return ShareManager::getInstance()->hasPendingDirectories();
	}, 1000);
}

StringList UploadPage::getVirtualFolders(const string& virtualName, const string& except) const {
	StringList folders;
	for(const auto& share: ShareManager::getInstance()->getDirectories()) {
		if(Util::stricmp(share.first, virtualName) == 0 && Util::stricmp(share.second, except) != 0) {
			folders.push_back(share.second);
		}
	}
	return folders;
}

void UploadPage::offerProfileShare(const string& virtualName, const string& realPath, const FavoriteHubEntryList& hubs,
	const StringList& groups)
{
	if(hubs.empty() && groups.empty()) {
		return;
	}
	tstring names;
	for(const auto hub: hubs) {
		if(!names.empty()) {
			names += _T("\r\n");
		}
		names += Text::toT(hub->getName().empty() ? hub->getServer() : hub->getName());
	}
	for(const auto& group: groups) {
		if(!names.empty()) {
			names += _T("\r\n");
		}
		names += str(TF_("Favorite hub group: %1%") % Text::toT(group));
	}
	const auto name = Text::toT(virtualName);
	if(dwt::MessageBox(this).show(str(TF_("These favorite hubs and groups share \"%1%\" with their own share profile:\r\n\r\n%2%\r\n\r\n"
		"Share the folder you added to \"%1%\" on them as well? If not, they no longer see \"%1%\" until the "
		"folder is added to their share profile (Favorite hubs > Properties, or Manage groups).") % name % names),
		_T(APPNAME) _T(" ") _T(VERSIONSTRING), dwt::MessageBox::BOX_YESNO, dwt::MessageBox::BOX_ICONQUESTION) != IDYES)
	{
		return;
	}
	for(const auto hub: hubs) {
		FavoriteManager::getInstance()->addShareDirectory(hub, realPath);
	}
	for(const auto& group: groups) {
		FavoriteManager::getInstance()->addGroupShareDirectory(group, realPath);
	}
	ClientManager::getInstance()->infoUpdated();
}

void UploadPage::addDirectory(const tstring& aPath) {
	tstring path = aPath;
	if( path[ path.length() -1 ] != _T('\\') )
		path += _T('\\');

	ShareManager* sm = ShareManager::getInstance();
	try {
		while(true) {
			ParamDlg dlg(this, T_("Virtual name"), T_("Name under which the others see the directory"), Text::toT(sm->validateVirtual(Util::getLastDir(Text::fromT(path)))));
			if(dlg.run() == IDOK) {
				const tstring& line = dlg.getValue();
				const string aLine = Text::fromT(line);
				if(sm->hasVirtual(sm->validateVirtual(aLine))) {
					if(dwt::MessageBox(this).show(str(TF_("A virtual directory named %1% already exists, do you wish to merge the contents?") % line),
						_T(APPNAME) _T(" ") _T(VERSIONSTRING), dwt::MessageBox::BOX_YESNO, dwt::MessageBox::BOX_ICONQUESTION) != IDYES) {
						continue;
					}
				}
				const string aPath = Text::fromT(path);
				const auto folders = getVirtualFolders(sm->validateVirtual(aLine), aPath);
				const auto hubs = FavoriteManager::getInstance()->getShareProfilesWith(folders);
				const auto groups = FavoriteManager::getInstance()->getGroupShareProfilesWith(folders);
				ShareManager::getInstance()->addDirectory(aPath, aLine);
				addRow(aLine, aPath);
				refreshTotalSize();
				watchScans();
				offerProfileShare(aLine, aPath, hubs, groups);
			}
			break;
		}
		SettingsManager::getInstance()->set(SettingsManager::LAST_SHARED_FOLDER, Text::fromT(aPath));
	} catch(const ShareException& e) {
		dwt::MessageBox(this).show(Text::toT(e.getError()), _T(APPNAME) _T(" ") _T(VERSIONSTRING),
			dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONSTOP);
	}
}
