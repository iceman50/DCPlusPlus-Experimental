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

#ifndef DCPLUSPLUS_WIN32_STATS_TAB_H
#define DCPLUSPLUS_WIN32_STATS_TAB_H

#include <win32/frames/experimental/ExperimentalTabs.h>

#include <dcpp/util/StatsTemplate.h>

/** The layout of the chat reports (/stats, /netstat, ...): an editor for each report's plain and RTF0
 * template, and a preview of what the report would send, made from this computer's values as you type.
 * Edits are saved to StatsTemplates.txt after a pause in typing; nothing else in that file is touched. */
class StatsTab : public ExperimentalTab {
public:
	StatsTab(TabViewPtr parent, LiveSettings& live);

	void refresh() override;
	void commit() override;

private:
	void build() override;

	/** The section of the file being edited: "stats", "stats-rich", ... */
	string selectedSection() const;
	bool selectedRich() const;

	/** Show the stored layout of the selected section; `keepEdit` leaves what is being typed. */
	void loadEditor();
	void handleSelectionChanged();
	void handleEdited();
	/** Write the edited layout to the file. */
	void save();
	void updatePreview();
	void ensureValues();
	void handleInsert();
	void handleResetLayout();
	void handleResetAll();
	void handleOpenFile();
	void setEditorStatus(const tstring& text);

	ComboBoxPtr reportBox;
	ComboBoxPtr formatBox;
	ComboBoxPtr insertBox;
	TextBoxPtr editor;
	ButtonPtr resetLayout;
	ButtonPtr resetAll;
	ButtonPtr openFile;
	LabelPtr editorStatus;
	RichTextBoxPtr preview;
	LabelPtr previewStatus;

	/** The section the editor's text belongs to, and the text as it is stored (so that an edit that
	 * changes nothing writes nothing). */
	string editedSection;
	string storedText;
	/** The layout file cannot be used, so editing is off until it is fixed or reset. */
	bool fileUnusable = false;
	bool loading = false;
	bool pending = false;

	dcpp::StatsTemplate::Values values;
	uint64_t valuesTime = 0;
};

#endif // !defined(DCPLUSPLUS_WIN32_STATS_TAB_H)
