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
#include <win32/frames/experimental/StatsTab.h>

#include <algorithm>

#include <dcpp/core/header/format.h>
#include <dcpp/message/RichText.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/util/Util.h>

#include <dwt/widgets/Button.h>
#include <dwt/widgets/ComboBox.h>
#include <dwt/widgets/Grid.h>
#include <dwt/widgets/GroupBox.h>
#include <dwt/widgets/Label.h>
#include <dwt/widgets/MessageBox.h>
#include <dwt/widgets/TextBox.h>

#include <win32/HtmlToRtf.h>
#include <win32/RichTextBox.h>
#include <win32/resource.h>
#include <win32/settings/base/LiveSettings.h>
#include <win32/util/AppAppearance.h>
#include <win32/util/ControlSeeds.h>
#include <win32/util/SystemStats.h>

using dwt::Button;
using dwt::Grid;
using dwt::GridInfo;
using dwt::Label;
using dwt::TextBox;
using namespace dcpp;

namespace {

/** How long the values in the preview are kept before they are read from the system again: reading them asks
 * every drive, which can wake a sleeping one, so it is not done on every key. */
constexpr uint64_t valuesLifetime = 30000;

/** Text for a Windows edit control: its line breaks are CR LF. */
tstring toEditorText(const string& text) {
	tstring result;
	result.reserve(text.size() + text.size() / 20);
	for(const auto c: Text::toT(text)) {
		if(c == L'\n') result += L'\r';
		result += c;
	}
	return result;
}

string fromEditorText(const tstring& text) {
	auto result = Text::fromT(text);
	result.erase(std::remove(result.begin(), result.end(), '\r'), result.end());
	return result;
}

/** Plain report text as the RTF that RichTextBox::setText takes. That wraps the text in an RTF document, where a line
 * break is a control word, not a character, and a backslash or brace starts something: written as they are, the
 * lines of a report would run together and a drive path such as C:\ would be read as RTF. (Characters beyond ASCII
 * are escaped by setText.) */
tstring plainToRtf(const string& text) {
	tstring result;
	result.reserve(text.size() + text.size() / 8);
	for(const auto c: Text::toT(text)) {
		switch(c) {
		case L'\r': break;
		case L'\n': result += _T("\\par "); break;
		case L'\t': result += _T("\\tab "); break;
		case L'\\': result += _T("\\\\"); break;
		case L'{': result += _T("\\{"); break;
		case L'}': result += _T("\\}"); break;
		default:
			// A layout can hold any character; a control character has no place in the RTF.
			if(c >= L' ') result += c;
		}
	}
	return result;
}

bool isBlank(const string& line) {
	return line.find_first_not_of(" \t") == string::npos;
}

/** What the file keeps of a layout: no blank lines before or after it. */
string trimBlankLines(const string& text) {
	vector<string> lines;
	for(size_t start = 0;;) {
		const auto end = text.find('\n', start);
		lines.push_back(text.substr(start, end == string::npos ? string::npos : end - start));
		if(end == string::npos) break;
		start = end + 1;
	}
	size_t first = 0, last = lines.size();
	while(first < last && isBlank(lines[first])) ++first;
	while(last > first && isBlank(lines[last - 1])) --last;
	string result;
	for(auto i = first; i < last; ++i) {
		if(i > first) result += '\n';
		result += lines[i];
	}
	return result;
}
}

StatsTab::StatsTab(TabViewPtr parent, LiveSettings& live) :
	ExperimentalTab(parent, T_("Chat reports"), IDH_EXPERIMENTALPAGE, live),
	reportBox(nullptr),
	formatBox(nullptr),
	insertBox(nullptr),
	editor(nullptr),
	resetLayout(nullptr),
	resetAll(nullptr),
	openFile(nullptr),
	editorStatus(nullptr),
	preview(nullptr),
	previewStatus(nullptr)
{
}

void StatsTab::build() {
	{
		auto group = addGroup(LEFT, T_("Report layout"), IDH_SETTINGS_EXPERIMENTAL_STATS, true);
		auto cur = group->addChild(Grid::Seed(5, 1));
		cur->column(0).mode = GridInfo::FILL;
		cur->row(2).mode = GridInfo::FILL;
		cur->row(2).size = cur->scale(220);
		cur->row(2).align = GridInfo::STRETCH;

		auto selectors = cur->addChild(Grid::Seed(1, 4));
		selectors->column(0).align = GridInfo::BOTTOM_RIGHT;
		selectors->column(1).mode = GridInfo::FILL;
		selectors->column(2).align = GridInfo::BOTTOM_RIGHT;
		selectors->column(3).mode = GridInfo::FILL;
		selectors->addChild(Label::Seed(T_("Report")))->setHelpId(IDH_SETTINGS_EXPERIMENTAL_STATS);
		reportBox = selectors->addChild(ControlSeeds::Dialog::comboBox);
		reportBox->setHelpId(IDH_SETTINGS_EXPERIMENTAL_STATS);
		reportBox->setAccessibleName(T_("Report to edit"));
		for(const auto& report: StatsTemplate::reports()) reportBox->addValue(Text::toT(report.title));
		reportBox->setSelected(0);
		selectors->addChild(Label::Seed(T_("Format")))->setHelpId(IDH_SETTINGS_EXPERIMENTAL_STATS);
		formatBox = selectors->addChild(ControlSeeds::Dialog::comboBox);
		formatBox->setHelpId(IDH_SETTINGS_EXPERIMENTAL_STATS);
		formatBox->setAccessibleName(T_("Report format to edit"));
		formatBox->addValue(T_("Plain chat (BDC++ layout)"));
		formatBox->addValue(T_("RTF0 (Markdown)"));
		formatBox->setSelected(0);

		auto insert = cur->addChild(Grid::Seed(1, 2));
		insert->column(0).align = GridInfo::BOTTOM_RIGHT;
		insert->column(1).mode = GridInfo::FILL;
		insert->addChild(Label::Seed(T_("Insert value")))->setHelpId(IDH_SETTINGS_EXPERIMENTAL_STATS_INSERT);
		insertBox = insert->addChild(ControlSeeds::Dialog::comboBox);
		insertBox->setHelpId(IDH_SETTINGS_EXPERIMENTAL_STATS_INSERT);
		insertBox->setAccessibleName(T_("Insert a value into the layout"));
		insertBox->addValue(T_("Choose a value to insert at the cursor..."));
		for(const auto& token: StatsTemplate::tokens()) {
			insertBox->addValue(Text::toT("%[" + string(token.name) + "]   " + token.description));
		}
		insertBox->setSelected(0);

		TextBox::Seed seed = ControlSeeds::Dialog::textBox;
		// Lines are not wrapped: a layout is made of lines, and a wrapped one reads as two.
		seed.style |= ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_HSCROLL;
		editor = cur->addChild(seed);
		editor->setHelpId(IDH_SETTINGS_EXPERIMENTAL_STATS_EDITOR);
		editor->setAccessibleName(T_("Report layout"));
		editor->setTextLimit(static_cast<int>(StatsTemplate::maxFileSize / 4));

		auto buttons = cur->addChild(Grid::Seed(1, 4));
		buttons->column(3).mode = GridInfo::FILL;
		resetLayout = buttons->addChild(Button::Seed(T_("&Reset this layout")));
		resetLayout->setHelpId(IDH_SETTINGS_EXPERIMENTAL_STATS_RESET);
		resetAll = buttons->addChild(Button::Seed(T_("Reset &all layouts...")));
		resetAll->setHelpId(IDH_SETTINGS_EXPERIMENTAL_STATS_RESET);
		openFile = buttons->addChild(Button::Seed(T_("&Open the file")));
		openFile->setHelpId(IDH_SETTINGS_EXPERIMENTAL_STATS_RESET);

		// Two lines high already (a long message goes on the second), so nothing moves or is cut off when
		// the first message appears.
		editorStatus = cur->addChild(Label::Seed(_T(" \r\n ")));
	}

	{
		auto group = addGroup(RIGHT, T_("Preview"), IDH_SETTINGS_EXPERIMENTAL_STATS_PREVIEW, true);
		auto content = group->addChild(Grid::Seed(2, 1));
		content->column(0).mode = GridInfo::FILL;
		content->row(0).mode = GridInfo::FILL;
		content->row(0).size = content->scale(220);
		content->row(0).align = GridInfo::STRETCH;
		RichTextBox::Seed seed = ControlSeeds::Dialog::richTextBox;
		seed.style |= ES_READONLY | WS_VSCROLL;
		preview = dwt::WidgetCreator<RichTextBox>::create(content, seed);
		preview->setHelpId(IDH_SETTINGS_EXPERIMENTAL_STATS_PREVIEW);
		preview->setAccessibleName(T_("Report preview"));
		AppAppearance::setColor(preview);
		previewStatus = content->addChild(Label::Seed(_T(" \r\n ")));
	}

	reportBox->onSelectionChanged([this] { handleSelectionChanged(); });
	formatBox->onSelectionChanged([this] { handleSelectionChanged(); });
	insertBox->onSelectionChanged([this] { handleInsert(); });
	editor->onUpdated([this] { handleEdited(); });
	editor->onKillFocus([this](dwt::Widget*) { save(); });
	resetLayout->onClicked([this] { handleResetLayout(); });
	resetAll->onClicked([this] { handleResetAll(); });
	openFile->onClicked([this] { handleOpenFile(); });

	// The file is read, and this computer asked for the values, once the tab is on screen.
	callAsync([this] {
		loadEditor();
		updatePreview();
	});
}

string StatsTab::selectedSection() const {
	const auto& reports = StatsTemplate::reports();
	const auto index = reportBox ? std::max(0, reportBox->getSelected()) : 0;
	return StatsTemplate::sectionName(reports[std::min<size_t>(index, reports.size() - 1)].section, selectedRich());
}

bool StatsTab::selectedRich() const {
	return formatBox && formatBox->getSelected() == 1;
}

void StatsTab::setEditorStatus(const tstring& text) {
	editorStatus->setText(text.empty() ? tstring(_T(" ")) : text);
}

void StatsTab::loadEditor() {
	string warning;
	const auto file = StatsTemplate::loadFile(StatsTemplate::filePath(), warning);
	fileUnusable = !warning.empty();
	editedSection = selectedSection();
	bool custom = false;
	storedText = StatsTemplate::sectionText(file, editedSection, &custom);

	loading = true;
	editor->setText(toEditorText(storedText));
	loading = false;
	pending = false;
	editor->setTimer(std::function<bool ()>(), 0);
	editor->setReadOnly(fileUnusable);
	resetLayout->setEnabled(!fileUnusable);
	insertBox->setEnabled(!fileUnusable);

	if(fileUnusable) {
		setEditorStatus(T_("StatsTemplates.txt can't be used (unreadable, too large or not UTF-8), so the built-in layout is shown.\r\nOpen the file to fix it, or reset all layouts."));
	} else if(custom) {
		setEditorStatus(T_("Your layout, from StatsTemplates.txt. Changes are saved as you type."));
	} else {
		setEditorStatus(T_("The built-in layout. Changes are saved to StatsTemplates.txt as you type."));
	}
}

void StatsTab::handleSelectionChanged() {
	if(loading) {
		return;
	}
	// What was typed belongs to the layout that was shown.
	save();
	loadEditor();
	updatePreview();
}

void StatsTab::handleEdited() {
	if(loading || fileUnusable) {
		return;
	}
	pending = true;
	// Restarting the timer on every edit saves once typing pauses.
	editor->setTimer([this] {
		save();
		return false;
	}, LiveSettings::typingPause);
	updatePreview();
}

void StatsTab::save() {
	editor->setTimer(std::function<bool ()>(), 0);
	// Compared with what is stored, not with a flag set by the edit's notification: the box tells of a change
	// through the message queue, and a layout may be left (or the window closed) before that has run.
	pending = false;
	if(fileUnusable) {
		return;
	}
	const auto body = trimBlankLines(fromEditorText(editor->getText()));
	if(body == storedText) {
		return;
	}
	try {
		const auto path = StatsTemplate::filePath();
		StatsTemplate::saveSection(path, editedSection, body);
		// What the file now has for the layout, so that showing it again later finds nothing different.
		string warning;
		storedText = StatsTemplate::sectionText(StatsTemplate::loadFile(path, warning), editedSection);
		setEditorStatus(T_("Saved to StatsTemplates.txt. The next report uses it."));
	} catch(const Exception& e) {
		pending = true; // tried again when the field is left or the window closes
		setEditorStatus(str(TF_("Not saved: %1%") % Text::toT(e.getError())));
	}
}

void StatsTab::commit() {
	if(editor) {
		save();
	}
}

void StatsTab::ensureValues() {
	const auto now = ::GetTickCount64();
	if(values.single.empty() || now - valuesTime > valuesLifetime) {
		values = SystemStats::collect();
		valuesTime = now;
	}
}

void StatsTab::updatePreview() {
	if(!preview) {
		return;
	}
	ensureValues();
	const bool rich = selectedRich();
	const auto text = StatsTemplate::expand(fromEditorText(editor->getText()), values, rich);

	tstring notes;
	const auto unknown = StatsTemplate::unknownNames(text);
	if(!unknown.empty()) {
		string names;
		for(const auto& name: unknown) names += (names.empty() ? "" : ", ") + string("%[") + name + "]";
		// On a line of its own, above what the preview says about the report.
		notes = str(TF_("Not a known value: %1%.\r\n") % Text::toT(names));
	}

	preview->setText(Util::emptyStringT);
	if(text.empty()) {
		previewStatus->setText(notes + T_("This layout produces nothing, so the report is not sent."));
		return;
	}

	if(!rich) {
		preview->setText(plainToRtf(text));
		previewStatus->setText(notes + str(TF_("%1% characters, sent to chat as written.") % text.size()));
	} else {
		const auto parsed = RichText::parse(text, static_cast<size_t>(std::max(1, SETTING(CHAT_LINK_MAX_LENGTH))));
		if(parsed.valid) {
			// The same rendering as a received RTF0 message.
			preview->addTextSteady(_T("{\\urtf1\n") + HtmlToRtf::convert(parsed.html, preview) + _T("}\n"));
		}
		tstring verdict;
		if(!parsed.valid) {
			verdict = T_("The Markdown is nested too deeply or cannot be parsed.");
		} else if(!parsed.safeToSend || !parsed.attachments.empty()) {
			verdict = T_("Links to files (magnets) are not allowed in a report, so /stats rtf will not send it.");
		} else if(!parsed.formatted) {
			verdict = T_("There is no Markdown formatting, so /stats rtf will not send it. Use a heading, bold text or a table.");
		} else if(!SETTING(ENABLE_RICH_TEXT)) {
			verdict = T_("RTF0 is turned off (Chat and sharing), so /stats rtf will not send it.");
		} else {
			auto prepared = text;
			verdict = RichText::prepareOutgoingMessage(prepared, true, string()) ?
				str(TF_("Ready to send with /stats rtf: %1% bytes.") % text.size()) :
				T_("The report is too large for RTF0 messages, so /stats rtf will not send it.");
		}
		previewStatus->setText(notes + verdict);
	}
	preview->setSelection(0, 0);
	preview->sendMessage(WM_VSCROLL, SB_TOP);
}

void StatsTab::handleInsert() {
	const auto selected = insertBox->getSelected();
	if(selected <= 0 || fileUnusable) {
		return;
	}
	const auto& tokens = StatsTemplate::tokens();
	if(static_cast<size_t>(selected) <= tokens.size()) {
		editor->replaceSelection(Text::toT("%[" + string(tokens[selected - 1].name) + "]"));
	}
	insertBox->setSelected(0);
	editor->setFocus();
}

void StatsTab::handleResetLayout() {
	if(fileUnusable) {
		return;
	}
	const auto section = selectedSection();
	try {
		StatsTemplate::saveSection(StatsTemplate::filePath(), section, StatsTemplate::defaultTemplate(section));
	} catch(const Exception& e) {
		setEditorStatus(str(TF_("Not reset: %1%") % Text::toT(e.getError())));
		return;
	}
	loadEditor();
	updatePreview();
	setEditorStatus(T_("This layout is back to the built-in one."));
}

void StatsTab::handleResetAll() {
	if(dwt::MessageBox(this).show(T_("Replace every report layout, plain and RTF0, with the built-in ones?\r\n"
		"Your file is kept as StatsTemplates.txt.bak."), T_("Reset report layouts"),
		dwt::MessageBox::BOX_YESNO, dwt::MessageBox::BOX_ICONQUESTION) != dwt::MessageBox::RETBOX_YES)
	{
		return;
	}
	try {
		SystemStats::resetTemplates();
	} catch(const Exception& e) {
		setEditorStatus(str(TF_("Not reset: %1%") % Text::toT(e.getError())));
		return;
	}
	loadEditor();
	updatePreview();
	setEditorStatus(T_("Every layout is back to the built-in one. Your previous file is StatsTemplates.txt.bak."));
}

void StatsTab::handleOpenFile() {
	// What was just typed is in the file the editor opens.
	save();
	try {
		SystemStats::openTemplateFile();
	} catch(const Exception& e) {
		setEditorStatus(str(TF_("The file could not be opened: %1%") % Text::toT(e.getError())));
		return;
	}
	setEditorStatus(T_("Opened StatsTemplates.txt. Save it there; this tab shows the change when you return."));
}

void StatsTab::refresh() {
	if(!editor || pending) {
		return;
	}
	// The file may have been changed by /stats edit, /stats reset or a text editor.
	string warning;
	const auto file = StatsTemplate::loadFile(StatsTemplate::filePath(), warning);
	const auto text = StatsTemplate::sectionText(file, editedSection);
	if(text != storedText || fileUnusable != !warning.empty()) {
		loadEditor();
		updatePreview();
	}
}
