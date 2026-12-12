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

#ifndef DCPLUSPLUS_WIN32_UPLOAD_PAGE_H
#define DCPLUSPLUS_WIN32_UPLOAD_PAGE_H

#include <memory>
#include <vector>

#include <dcpp/core/header/typedefs.h>

#include <win32/settings/base/PropPage.h>

class UploadPage : public PropPage
{
public:
	UploadPage(dwt::Widget* parent);
	virtual ~UploadPage();

	virtual void layout();
	virtual void write();

private:
	struct DirectoryRow {
		string virtualPath;
		string realPath;
	};

	ItemList items;
	std::vector<std::unique_ptr<DirectoryRow>> directoryRows;

	TablePtr directories;
	LabelPtr total;

	ButtonPtr rename;
	ButtonPtr remove;
	/** Set while the page checks rows itself, so that only the user's clicks change the default share. */
	bool updatingChecks;

	void handleDoubleClick();
	bool handleKeyDown(int c);
	void handleSelectionChanged();
	void handleDragDrop(const TStringList& files);
	void handleItemChanged(const NMLISTVIEW& item);
	void handleAddClicked();
	void handleRenameClicked();
	void handleRemoveClicked();
	void addRow(const string& virtualPath, const string& realPath);
	DirectoryRow* getDirectoryRow(int row);
	void fillList();
	void refreshTotalSize();
	/** Check the rows of the folders in the default share. */
	void refreshDefaultShare();
	tstring sizeText(const string& realPath) const;
	void refreshSizes();
	void watchScans();
	void addDirectory(const tstring& aPath);
	/** The folders already shared under a virtual name, other than `except`. */
	StringList getVirtualFolders(const string& virtualName, const string& except = Util::emptyString) const;
	/** A folder joined a virtual name: offer to add it to the share profiles of the hubs and the
	 * favorite hub groups that shared that name, which otherwise stop seeing the name. */
	void offerProfileShare(const string& virtualName, const string& realPath, const FavoriteHubEntryList& hubs,
		const StringList& groups);
};

#endif // !defined(DCPLUSPLUS_WIN32_UPLOAD_PAGE_H)
