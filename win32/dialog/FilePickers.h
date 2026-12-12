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

#ifndef DCPLUSPLUS_WIN32_FILEPICKERS_H
#define DCPLUSPLUS_WIN32_FILEPICKERS_H

#include <dwt/forward.h>
#include <dwt/Widget.h>
#include <dwt/tstring.h>
#include <vector>
namespace FilePickers {
extern std::vector<dwt::tstring> lastDirs;
/** Remember a folder chosen in a "Download to > Browse..." dialog: the Download to menus list it
for this session, and the next of those dialogs starts in it, after a restart as well. */
void addLastDir(const dwt::tstring& dir);
/** The folder a "Download to > Browse..." dialog starts in: the last one chosen in such a dialog
while it still exists, otherwise the download folder. Ends with a path separator. */
dwt::tstring getDownloadToFolder();
bool browseSaveFile(dwt::Widget* parent, dwt::tstring& file);
bool browseFileList(dwt::Widget* parent, dwt::tstring& file);
}

#endif
