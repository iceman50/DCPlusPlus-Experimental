/*
 * Copyright (C) 2026 iceman50
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef DCPLUSPLUS_DCPP_STATS_TEMPLATE_H
#define DCPLUSPLUS_DCPP_STATS_TEMPLATE_H

#include <map>
#include <string>
#include <vector>

namespace dcpp {

using std::map;
using std::string;
using std::vector;

/** Layout of the chat statistics reports (/stats, /netstat, /diskinfo, ...).
 *
 * The data comes from the platform (win32/util/SystemStats); the layout comes from templates.
 * Every report has a plain template, laid out like the BDC++ reports, and a "-rich" template
 * written in Markdown for hubs and chats that support RTF0. The built-in templates can be
 * replaced by the user: StatsTemplates.txt in the configuration folder holds sections such as
 * "[stats]" and "[stats-rich]", and a section that is missing falls back to the built-in one.
 *
 * Template text is plain lines. "%[name]" is replaced by a value (a name is letters, digits,
 * "_" and "."; unknown names are left as they are, so a typo stays visible). A line that uses
 * a repeating value such as "%[drive.path]" is written once for every drive, and left out when
 * there are none. "\t" is a tab, "\n" an extra line break and "\\" a backslash. Lines that
 * start with ";" are comments.
 */
class StatsTemplate {
public:
	/** One item of a repeating group, such as a drive: "path" -> "C:\". */
	typedef map<string, string> Row;

	/** What a report is made of: single values ("os", "uptime.client") and groups of rows
	 * ("drive", "gpu"). Names are lower case; row names do not include the group prefix. */
	struct Values {
		map<string, string> single;
		map<string, vector<Row>> groups;

		void set(const string& name, string value) { single[name] = std::move(value); }
		/** Makes a group known (and so its lines optional) even when it has no rows. */
		void declareGroup(const string& group) { groups[group]; }
		Row& addRow(const string& group) { groups[group].emplace_back(); return groups[group].back(); }
	};

	struct Token {
		const char* name;
		const char* description;
	};

	struct Report {
		const char* section;       // "stats"; the rich one is section + "-rich"
		const char* title;
	};

	/** The reports that exist, in the order they appear in the template file. */
	static const vector<Report>& reports();

	/** Every name a template may use, with a one-line description. */
	static const vector<Token>& tokens();

	/** The section name of a report: "stats" or "stats-rich". */
	static string sectionName(const string& report, bool rich) { return rich ? report + "-rich" : report; }

	/** True for the name of one of the reports (ignoring case); sets `canonical` to the lower case name. */
	static bool isReport(const string& name, string* canonical = nullptr);

	/** The built-in template of a section ("stats", "stats-rich", ...); empty if there is none. */
	static string defaultTemplate(const string& section);

	/** The whole template file with the built-in templates and a list of the names, for the user to edit. */
	static string defaultFile();

	/** The text of one section of a template file, with leading and trailing blank lines removed.
	 * `found` tells whether the section is in the file at all (an empty section is found but empty). */
	static string findSection(const string& fileText, const string& section, bool& found);

	/** Expands the lines of one template with the values. Does not add anything around the lines.
	 * With `markdown`, a value cannot turn into formatting or break a table. */
	static string expand(const string& body, const Values& values, bool markdown = false);

	struct Result {
		string text;
		string warning;   // something the user should know, such as an unreadable template file
		bool ok = false;
	};

	/** Renders a report from the template file text (empty = built-in templates only). */
	static Result render(const string& fileText, const string& report, bool rich, const Values& values);

	/** The text of a section as it is in effect: the user's, or the built-in one where the file does not have it.
	 * `custom` is set when it comes from the file. */
	static string sectionText(const string& fileText, const string& section, bool* custom = nullptr);

	/** The file text with one section's body replaced (added at the end if it is missing); every other line
	 * stays as it is, and so do the file's line breaks. An empty file text starts from the built-in file. */
	static string replaceSection(const string& fileText, const string& section, const string& body);

	/** The names that a rendered report still has as "%[name]", which no value replaced: typos. */
	static vector<string> unknownNames(const string& text);

	/** Path of the user's template file. */
	static string filePath();

	/** Stores one section in the user's template file, creating the file (from the built-in one) if needed.
	 * Throws if the file exists but cannot be used, so that nothing in it is overwritten by mistake. */
	static void saveSection(const string& path, const string& section, const string& body);

	/** Reads the template file; empty when it does not exist or cannot be used (`warning` says why). */
	static string loadFile(const string& path, string& warning);

	/** Writes the built-in template file, keeping an existing one as ".bak". Throws on failure. */
	static void writeDefaultFile(const string& path, bool keepBackup);

	static constexpr size_t maxFileSize = 256 * 1024;
	static constexpr size_t maxOutputSize = 16 * 1024;
};

} // namespace dcpp

#endif
