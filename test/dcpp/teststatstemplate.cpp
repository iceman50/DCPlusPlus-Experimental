// Copyright (C) 2026 iceman50. GPL-3.0-or-later.
#include "testbase.h"

#include <filesystem>

#include <dcpp/core/io/File.h>
#include <dcpp/message/RichText.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/util/StatsTemplate.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>

using namespace dcpp;

namespace {

typedef StatsTemplate::Values Values;

// Realistic values with nothing that Markdown would treat as formatting.
Values realistic() {
	Values v;
	v.set("app", "DC++ Experimental");
	v.set("version", "0.8842-RC4");
	v.set("version.full", "0.8842-RC4 [Build: 312]");
	v.set("build", "312");
	v.set("compiler", "MinGW-w64 GCC 13.2.0");
	v.set("built", "Dec  1 2026 17:02:38");
	v.set("uptime.client", "1 day 2 hours 3 minutes");
	v.set("uptime.system", "5 days 1 hour 2 minutes");
	v.set("os", "Windows 11 Version 24H2 Professional 64-bit (build 26100.1)");
	v.set("cpu", "Test CPU 9000");
	v.set("clock", "3.70 GHz");
	v.set("cores", "8");
	v.set("threads", "16");
	v.set("ram.free", "8 GiB");
	v.set("ram.total", "32 GiB");
	v.set("ram.used", "75");
	v.set("ram.usedbytes", "24 GiB");
	v.set("storage.free", "1 TiB");
	v.set("storage.total", "2 TiB");
	v.set("resolution", "2560x1440");
	v.declareGroup("gpu");
	auto& gpu = v.addRow("gpu");
	gpu["name"] = "Test GPU";
	gpu["vram"] = "8 GiB";
	v.set("lib.zlib", "1.3.2");
	v.set("lib.bzip2", "1.0.8");
	v.set("lib.openssl", "3.5.8 - 25 Aug 2026");
	v.set("lib.miniupnpc", "2.3.3");
	v.set("lib.geoip", "1.14.1");
	v.set("lib.sqlite", "3.53.4");
	v.set("lib.zstd", "1.5.7");
	v.set("net.session_up", "1 GiB");
	v.set("net.total_up", "10 GiB");
	v.set("net.uploads", "2");
	v.set("net.up_speed", "3 MiB");
	v.set("net.session_down", "2 GiB");
	v.set("net.total_down", "20 GiB");
	v.set("net.downloads", "1");
	v.set("net.down_speed", "4 MiB");
	v.set("net.ratio", "0.50");
	v.declareGroup("drive");
	auto& c = v.addRow("drive");
	c["path"] = "C:\\"; c["free"] = "100 GiB"; c["total"] = "200 GiB"; c["type"] = "Fixed"; c["note"] = "";
	auto& e = v.addRow("drive");
	e["path"] = "E:\\"; e["free"] = "1 GiB"; e["total"] = "2 GiB"; e["type"] = "Removable"; e["note"] = " (removable)";
	v.set("drives.free", "101 GiB");
	v.set("drives.total", "202 GiB");
	v.set("drives.count", "2");
	return v;
}

string render(const string& report, bool rich = false, const string& file = string()) {
	const auto result = StatsTemplate::render(file, report, rich, realistic());
	EXPECT_TRUE(result.ok) << result.warning;
	return result.text;
}

// Names used as "%[name]" in a template, lower case.
vector<string> tokensIn(const string& text) {
	vector<string> names;
	for(auto pos = text.find("%["); pos != string::npos; pos = text.find("%[", pos + 1)) {
		const auto end = text.find(']', pos);
		if(end != string::npos) names.push_back(text.substr(pos + 2, end - pos - 2));
	}
	return names;
}

} // namespace

class teststatstemplate : public ::testing::Test {
protected:
	void SetUp() override {
		SettingsManager::newInstance();
		directory = (std::filesystem::temp_directory_path() / "dcpp-stats-template-test").string() + "\\";
		std::filesystem::remove_all(directory);
		std::filesystem::create_directories(directory);
	}
	void TearDown() override {
		SettingsManager::deleteInstance();
		std::filesystem::remove_all(directory);
	}
	string directory;
};

TEST_F(teststatstemplate, values_are_substituted_and_unknown_names_stay_visible) {
	Values v;
	v.set("os", "Windows");
	EXPECT_EQ(StatsTemplate::expand("OS: %[os] / %[OS] / %[typo] / 100% / %[ / %[] / %[a b]", v),
		"OS: Windows / Windows / %[typo] / 100% / %[ / %[] / %[a b]");
}

TEST_F(teststatstemplate, escapes_comments_and_blank_lines) {
	Values v;
	v.set("a", "x\\y");
	// "\t" tab, "\s" space, "\n" extra line break, "\\" backslash; other backslashes are left for Markdown.
	EXPECT_EQ(StatsTemplate::expand("; a comment\nA\\tB\\s\\\\ \\* %[a]\n\n; another\nlast\\n", v), "A\tB \\ \\* x\\y\n\nlast\n");
}

TEST_F(teststatstemplate, a_line_with_a_repeating_value_is_written_for_each_row_or_not_at_all) {
	Values v;
	v.set("n", "2");
	v.declareGroup("drive");
	v.declareGroup("gpu");
	v.addRow("drive")["path"] = "C:\\";
	v.addRow("drive")["path"] = "D:\\";
	EXPECT_EQ(StatsTemplate::expand("head %[n]\n- %[drive.path]\ngpu %[gpu.name]\ntail", v), "head 2\n- C:\\\n- D:\\\ntail");
	// A value that the group's rows lack is left as typed, and another group's value on the line is empty.
	EXPECT_EQ(StatsTemplate::expand("%[drive.missing] [%[gpu.name]]", v), "%[drive.missing] []\n%[drive.missing] []");
}

TEST_F(teststatstemplate, values_cannot_carry_control_characters_or_markdown) {
	Values v;
	v.set("v", "a\r\nb\tc\x01|*_[x]<y>`~\\");
	EXPECT_EQ(StatsTemplate::expand("%[v]", v), "a  b c |*_[x]<y>`~\\");
	EXPECT_EQ(StatsTemplate::expand("%[v]", v, true), "a  b c \\|\\*\\_\\[x\\]\\<y\\>\\`\\~\\\\");
}

TEST_F(teststatstemplate, output_is_limited) {
	Values v;
	v.set("x", string(1000, 'x'));
	string body;
	for(int i = 0; i < 100; ++i) body += "%[x]\n";
	EXPECT_LE(StatsTemplate::expand(body, v).size(), StatsTemplate::maxOutputSize);
}

TEST_F(teststatstemplate, sections_are_found_trimmed_and_unknown_brackets_are_text) {
	const string file =
		"ignored preamble\n[stats]\n\n\nfirst\n[not a section]\n\nsecond\n\n\n[netstat]\r\nnet\r\n[STATS]\nduplicate\n[uptime]\n\n";
	bool found = false;
	EXPECT_EQ(StatsTemplate::findSection(file, "stats", found), "first\n[not a section]\n\nsecond");
	EXPECT_TRUE(found);
	EXPECT_EQ(StatsTemplate::findSection(file, "NetStat", found), "net");
	EXPECT_TRUE(found);
	EXPECT_EQ(StatsTemplate::findSection(file, "uptime", found), "");
	EXPECT_TRUE(found);
	EXPECT_EQ(StatsTemplate::findSection(file, "libs", found), "");
	EXPECT_FALSE(found);
}

TEST_F(teststatstemplate, a_user_section_replaces_the_built_in_one_and_a_missing_one_falls_back) {
	const string file = "[uptime]\nUp: %[uptime.client]\n";
	EXPECT_EQ(render("uptime", false, file), "Up: 1 day 2 hours 3 minutes");
	EXPECT_EQ(render("uptime", true, file), StatsTemplate::expand(StatsTemplate::defaultTemplate("uptime-rich"), realistic(), true));
	const auto empty = StatsTemplate::render("[uptime]\n\n[stats]\nx", "uptime", false, realistic());
	EXPECT_FALSE(empty.ok);
	EXPECT_NE(empty.warning.find("[uptime]"), string::npos);
	EXPECT_FALSE(StatsTemplate::render(string(), "nope", false, realistic()).ok);
	string canonical;
	EXPECT_TRUE(StatsTemplate::isReport("SysInfo", &canonical) == false);
	EXPECT_TRUE(StatsTemplate::isReport("NetStat", &canonical));
	EXPECT_EQ(canonical, "netstat");
}

// The plain reports are the BDC++ ones: same lines, same tabs, same line breaks.
TEST_F(teststatstemplate, plain_reports_match_the_bdcpp_layout_exactly) {
	EXPECT_EQ(render("stats"),
		"\n_[ DC++ Experimental 0.8842-RC4 Client Information ]_\n"
		" |\n"
		" | Uptime\n"
		" |\tCLI\t1 day 2 hours 3 minutes\n"
		" |\tSYS\t5 days 1 hour 2 minutes\n"
		" |\n"
		" | Client\n"
		" |\tAPP\tDC++ Experimental\n"
		" |\tVER\t0.8842-RC4\n"
		" |\tCMP\tMinGW-w64 GCC 13.2.0\n"
		" |\tDOB\tDec  1 2026 17:02:38\n"
		" |\n"
		" | System\n"
		" |\tOS\tWindows 11 Version 24H2 Professional 64-bit (build 26100.1)\n"
		" |\tCPU\tTest CPU 9000\n"
		" |\tCLK\t3.70 GHz\n"
		" |\tTHD\t16\n"
		" |\tRAM\t8 GiB / 32 GiB (75% used)\n"
		" |\tSTR\t1 TiB/2 TiB (free/total)\n"
		" |\tGFX\tTest GPU\n"
		" |\tRES\t2560x1440\n"
		" |\n"
		" | Libs\n"
		" |\tZLib version: 1.3.2\n"
		" |\tBZip2 version: 1.0.8\n"
		" |\tOpenSSL version: 3.5.8 - 25 Aug 2026\n"
		" |\tMiniUPnPc version: 2.3.3\n"
		" |\tGeoIP2 version: 1.14.1\n"
		" |\tSQLite version: 3.53.4\n"
		" |\tZstandard version: 1.5.7\n");

	EXPECT_EQ(render("netstat"),
		"\n_[ DC++ Experimental 0.8842-RC4 Network Statistics ]_\n"
		" |\n"
		" | Uploads\n"
		" |\tSUL\t1 GiB\n"
		" |\tTUL\t10 GiB\n"
		" |\tRUL\t2 Running Upload(s)\n"
		" |\tULS\t3 MiB/s\n"
		" |\n"
		" | Downloads\n"
		" |\tSDL\t2 GiB\n"
		" |\tTDL\t20 GiB\n"
		" |\tRDL\t1 Running Download(s)\n"
		" |\tDLS\t4 MiB/s\n"
		" |\n"
		" | Ratio\t0.50\n");

	EXPECT_EQ(render("diskinfo"),
		"\n\n_[ DC++ Experimental 0.8842-RC4 Drive Statistics ]_\n"
		" |\t Mount path: C:\\  \tDrive space (free/total) 100 GiB/200 GiB\n"
		" |\t Mount path: E:\\  \tDrive space (free/total) 1 GiB/2 GiB (removable)\n"
		" |\t \n"
		" | \t Total drive space (free/total): 101 GiB / 202 GiB\n"
		" |\t Total drive count: 2\n");

	EXPECT_EQ(render("uptime"),
		"\n | DC++ Experimental 0.8842-RC4 Uptime\n"
		" |\tCLI\t1 day 2 hours 3 minutes\n"
		" |\tSYS\t5 days 1 hour 2 minutes");
	EXPECT_EQ(render("diskfree"), "1 TiB/2 TiB");
	EXPECT_EQ(render("cinfo"),
		"\n | Client\n |\tAPP\tDC++ Experimental\n |\tVER\t0.8842-RC4\n |\tCMP\tMinGW-w64 GCC 13.2.0\n |\tDOB\tDec  1 2026 17:02:38");
	EXPECT_NE(render("osinfo").find("\n | System\n |\tOS\tWindows 11"), string::npos);
	EXPECT_EQ(render("libs").find("\n | Libs\n |\tZLib version: 1.3.2\n"), 0u);
}

TEST_F(teststatstemplate, every_built_in_template_uses_only_known_names_and_leaves_nothing_behind) {
	for(const auto& report: StatsTemplate::reports()) {
		for(const bool rich: { false, true }) {
			const auto section = StatsTemplate::sectionName(report.section, rich);
			const auto body = StatsTemplate::defaultTemplate(section);
			ASSERT_FALSE(body.empty()) << section;
			for(const auto& name: tokensIn(body)) {
				bool known = false;
				for(const auto& token: StatsTemplate::tokens()) known = known || name == token.name;
				EXPECT_TRUE(known) << section << " uses unknown %[" << name << "]";
			}
			const auto text = render(report.section, rich);
			EXPECT_EQ(text.find("%["), string::npos) << section;
			EXPECT_LE(text.size(), StatsTemplate::maxOutputSize) << section;
		}
	}
	// Names that are in the list are all provided by the sample (so the list and the data agree).
	const auto values = realistic();
	for(const auto& token: StatsTemplate::tokens()) {
		const string name = token.name;
		const auto dot = name.find('.');
		const auto group = dot == string::npos ? string() : name.substr(0, dot);
		if(values.groups.count(group)) {
			EXPECT_TRUE(values.groups.at(group).front().count(name.substr(dot + 1))) << name;
		} else {
			EXPECT_TRUE(values.single.count(name)) << name;
		}
	}
}

TEST_F(teststatstemplate, rich_reports_are_valid_markdown_that_can_be_sent_as_rtf0) {
	for(const auto& report: StatsTemplate::reports()) {
		const auto text = render(report.section, true);
		const auto parsed = RichText::parse(text, 2048);
		EXPECT_TRUE(parsed.valid) << report.section;
		EXPECT_TRUE(parsed.safeToSend) << report.section;
		EXPECT_TRUE(parsed.formatted) << report.section;
		EXPECT_TRUE(parsed.attachments.empty()) << report.section;
		EXPECT_LE(text.size(), static_cast<size_t>(SETTING(RICH_TEXT_MAX_SIZE))) << report.section;
		string outgoing = text;
		EXPECT_TRUE(RichText::prepareOutgoingMessage(outgoing, true, "adc://hub.example:411")) << report.section;
	}
	// The big ones render as real tables.
	EXPECT_NE(RichText::parse(render("stats", true), 2048).html.find("rtfTable"), string::npos);
	EXPECT_NE(RichText::parse(render("diskinfo", true), 2048).html.find("rtfTable"), string::npos);
}

TEST_F(teststatstemplate, hostile_values_do_not_change_a_rich_report) {
	auto values = realistic();
	values.set("cpu", "x |\n# Heading\n[link](http://example.test) <b>bold</b> ![i](magnet:?xt=urn:tree:tiger:AAAA&xl=1) **y**");
	const auto result = StatsTemplate::render(string(), "stats", true, values);
	ASSERT_TRUE(result.ok);
	const auto parsed = RichText::parse(result.text, 2048);
	EXPECT_TRUE(parsed.valid);
	EXPECT_TRUE(parsed.attachments.empty());
	// Raw HTML stays text, and the value did not become a heading (the only one is the report's own).
	EXPECT_NE(parsed.html.find("&lt;b&gt;bold&lt;/b&gt;"), string::npos);
	size_t headings = 0;
	for(auto pos = parsed.html.find("rtfHeading"); pos != string::npos; pos = parsed.html.find("rtfHeading", pos + 1)) ++headings;
	EXPECT_EQ(headings, 1u);
	EXPECT_NE(result.text.find("| CPU | x \\| # Heading"), string::npos);
}

TEST_F(teststatstemplate, the_default_file_round_trips_and_is_what_a_missing_file_gives) {
	const auto path = directory + "StatsTemplates.txt";
	string warning;
	EXPECT_EQ(StatsTemplate::loadFile(path, warning), "");
	EXPECT_TRUE(warning.empty());

	StatsTemplate::writeDefaultFile(path, true);
	const auto text = StatsTemplate::loadFile(path, warning);
	EXPECT_TRUE(warning.empty()) << warning;
	EXPECT_EQ(text.find('\r') == string::npos, false) << "the file is written with Windows line breaks";
	const auto values = realistic();
	for(const auto& report: StatsTemplate::reports()) {
		for(const bool rich: { false, true }) {
			const auto section = StatsTemplate::sectionName(report.section, rich);
			bool found = false;
			StatsTemplate::findSection(text, section, found);
			EXPECT_TRUE(found) << section;
			EXPECT_EQ(StatsTemplate::render(text, report.section, rich, values).text,
				StatsTemplate::render(string(), report.section, rich, values).text) << section;
		}
	}
	// Every name is listed in the file's header.
	for(const auto& token: StatsTemplate::tokens()) {
		EXPECT_NE(text.find(string("%[") + token.name + "]"), string::npos) << token.name;
	}
}

TEST_F(teststatstemplate, resetting_keeps_the_old_file_as_a_backup) {
	const auto path = directory + "StatsTemplates.txt";
	{
		File out(path, File::WRITE, File::CREATE | File::TRUNCATE);
		out.write(string("[uptime]\nmine\n"));
	}
	StatsTemplate::writeDefaultFile(path, true);
	EXPECT_EQ(File(path + ".bak", File::READ, File::OPEN).read(), "[uptime]\nmine\n");
	string warning;
	EXPECT_NE(StatsTemplate::loadFile(path, warning).find("[uptime]"), string::npos);
	EXPECT_EQ(File::getSize(path + ".tmp"), -1);
	// A second reset replaces the backup rather than failing.
	StatsTemplate::writeDefaultFile(path, true);
	EXPECT_NE(File(path + ".bak", File::READ, File::OPEN).read().find("; Layout of the chat reports"), string::npos);
}

TEST_F(teststatstemplate, unusable_template_files_are_reported_and_ignored) {
	string warning;
	const auto path = directory + "bad.txt";
	{
		File out(path, File::WRITE, File::CREATE | File::TRUNCATE);
		out.write(string("[uptime]\n\xff\xfe broken\n"));
	}
	EXPECT_EQ(StatsTemplate::loadFile(path, warning), "");
	EXPECT_NE(warning.find("UTF-8"), string::npos);

	warning.clear();
	{
		File out(path, File::WRITE, File::CREATE | File::TRUNCATE);
		out.write(string("\xEF\xBB\xBF[uptime]\nbom\n"));
	}
	EXPECT_EQ(StatsTemplate::loadFile(path, warning), "[uptime]\nbom\n");
	EXPECT_TRUE(warning.empty());

	{
		File out(path, File::WRITE, File::CREATE | File::TRUNCATE);
		out.write(string(StatsTemplate::maxFileSize + 1, 'x'));
	}
	EXPECT_EQ(StatsTemplate::loadFile(path, warning), "");
	EXPECT_NE(warning.find("larger"), string::npos);
}

TEST_F(teststatstemplate, replacing_a_section_leaves_the_rest_of_the_file_alone) {
	const string file = "; preamble\n\n[stats]\nold\nold two\n\n[uptime]\nup\n\n[netstat]\nnet\n";
	EXPECT_EQ(StatsTemplate::replaceSection(file, "stats", "new\n\nnew two\n\n"),
		"; preamble\n\n[stats]\nnew\n\nnew two\n\n[uptime]\nup\n\n[netstat]\nnet\n");
	// The last section, with the file's own (Windows) line breaks.
	EXPECT_EQ(StatsTemplate::replaceSection("[stats]\r\nold\r\n[netstat]\r\nnet\r\n", "netstat", "x"),
		"[stats]\r\nold\r\n[netstat]\r\nx\r\n");
	// A section the file does not have is added at the end.
	EXPECT_EQ(StatsTemplate::replaceSection("[stats]\nold\n", "libs", "mine"), "[stats]\nold\n\n[libs]\nmine\n");
	// Only the first of a repeated section is replaced; an unrelated bracket line is text.
	EXPECT_EQ(StatsTemplate::replaceSection("[uptime]\na\n[not one]\n[uptime]\nb\n", "uptime", "c"), "[uptime]\nc\n\n[uptime]\nb\n");
	// Replacing with what is there changes nothing the parser can see.
	bool found = false;
	EXPECT_EQ(StatsTemplate::findSection(StatsTemplate::replaceSection(file, "uptime", "up"), "uptime", found), "up");
	EXPECT_EQ(StatsTemplate::replaceSection(file, "uptime", "up"), file);
}

TEST_F(teststatstemplate, a_new_file_starts_from_the_built_in_layouts) {
	const auto text = StatsTemplate::replaceSection(string(), "uptime", "Up: %[uptime.client]");
	EXPECT_NE(text.find("\r\n"), string::npos);
	EXPECT_EQ(StatsTemplate::sectionText(text, "uptime"), "Up: %[uptime.client]");
	for(const auto& report: StatsTemplate::reports()) {
		for(const bool rich: { false, true }) {
			const auto section = StatsTemplate::sectionName(report.section, rich);
			if(section == "uptime") continue;
			bool found = false;
			EXPECT_EQ(StatsTemplate::sectionText(text, section), StatsTemplate::findSection(StatsTemplate::defaultFile(), section, found)) << section;
			EXPECT_TRUE(found) << section;
		}
	}
}

TEST_F(teststatstemplate, section_text_is_the_users_or_the_built_in) {
	bool custom = true;
	EXPECT_EQ(StatsTemplate::sectionText("[uptime]\nmine\n", "libs", &custom), StatsTemplate::defaultTemplate("libs"));
	EXPECT_FALSE(custom);
	EXPECT_EQ(StatsTemplate::sectionText("[uptime]\nmine\n", "uptime", &custom), "mine");
	EXPECT_TRUE(custom);
	EXPECT_EQ(StatsTemplate::sectionText("[uptime]\n\n", "uptime", &custom), "");
	EXPECT_TRUE(custom);
	EXPECT_EQ(StatsTemplate::sectionText(string(), "uptime", &custom), StatsTemplate::defaultTemplate("uptime"));
	EXPECT_FALSE(custom);
}

TEST_F(teststatstemplate, names_no_value_replaced_are_listed_once_each) {
	EXPECT_EQ(StatsTemplate::unknownNames("a %[typo] b %[Typo] %[drive.pth] 100% %[] %[x y]"), (vector<string> { "typo", "drive.pth" }));
	EXPECT_TRUE(StatsTemplate::unknownNames("nothing here").empty());
	// What a report makes of a misspelled name is exactly what is listed.
	Values v;
	v.set("os", "Windows");
	EXPECT_EQ(StatsTemplate::unknownNames(StatsTemplate::expand("%[os] %[oss]", v)), (vector<string> { "oss" }));
}

TEST_F(teststatstemplate, saving_a_section_creates_and_updates_the_file_without_losing_anything) {
	const auto path = directory + "StatsTemplates.txt";
	StatsTemplate::saveSection(path, "uptime", "First: %[uptime.client]");
	string warning;
	auto text = StatsTemplate::loadFile(path, warning);
	EXPECT_TRUE(warning.empty()) << warning;
	EXPECT_EQ(StatsTemplate::sectionText(text, "uptime"), "First: %[uptime.client]");
	EXPECT_NE(text.find("[netstat]"), string::npos) << "a new file has every built-in layout";

	StatsTemplate::saveSection(path, "libs-rich", "**Mine** %[lib.zlib]");
	text = StatsTemplate::loadFile(path, warning);
	EXPECT_EQ(StatsTemplate::sectionText(text, "uptime"), "First: %[uptime.client]");
	EXPECT_EQ(StatsTemplate::sectionText(text, "libs-rich"), "**Mine** %[lib.zlib]");
	EXPECT_EQ(File::getSize(path + ".tmp"), -1);

	// The user's edits to other parts of the file survive a save.
	{
		File out(path, File::WRITE, File::CREATE | File::TRUNCATE);
		out.write(string("; my notes\n[uptime]\nmine\n[cinfo]\nci\n"));
	}
	StatsTemplate::saveSection(path, "cinfo", "edited");
	EXPECT_EQ(File(path, File::READ, File::OPEN).read(), "; my notes\n[uptime]\nmine\n[cinfo]\nedited\n");
}

TEST_F(teststatstemplate, a_long_report_is_cut_between_characters) {
	// 16384 bytes of three-byte characters ends in the middle of one: the cut must come before it.
	Values v;
	string euros;
	for(int i = 0; i < 6000; ++i) euros += "\xE2\x82\xAC";
	v.set("x", euros);
	const auto text = StatsTemplate::expand("%[x]", v);
	EXPECT_LE(text.size(), StatsTemplate::maxOutputSize);
	EXPECT_EQ(text.size(), 16383u);
	EXPECT_TRUE(Text::validateUtf8(text));
	// And over several lines, where the limit is reached between them.
	string body;
	for(int i = 0; i < 100; ++i) body += "%[x]\n";
	EXPECT_TRUE(Text::validateUtf8(StatsTemplate::expand(body, v, true)));
}

TEST_F(teststatstemplate, a_failed_write_leaves_nothing_behind) {
	const auto path = directory + "StatsTemplates.txt";
	std::filesystem::create_directories(path); // a folder where the file should go
	EXPECT_THROW(StatsTemplate::writeDefaultFile(path, false), Exception);
	EXPECT_EQ(File::getSize(path + ".tmp"), -1) << "a half-written file was left beside the layout file";
}

TEST_F(teststatstemplate, saving_refuses_what_would_damage_the_file) {
	const auto path = directory + "StatsTemplates.txt";
	EXPECT_THROW(StatsTemplate::saveSection(path, "nonsense", "x"), Exception);
	EXPECT_THROW(StatsTemplate::saveSection(path, "nonsense-rich", "x"), Exception);
	EXPECT_THROW(StatsTemplate::saveSection(path, "uptime", "fine\n[netstat]\nnot fine"), Exception);
	EXPECT_THROW(StatsTemplate::saveSection(path, "uptime", string(StatsTemplate::maxFileSize, 'x')), Exception);
	EXPECT_EQ(File::getSize(path), -1) << "a refused save must not create the file";

	// A file that cannot be read is left exactly as it is.
	const string broken = "[uptime]\n\xff\xfe mine\n";
	{
		File out(path, File::WRITE, File::CREATE | File::TRUNCATE);
		out.write(broken);
	}
	EXPECT_THROW(StatsTemplate::saveSection(path, "libs", "x"), Exception);
	EXPECT_EQ(File(path, File::READ, File::OPEN).read(), broken);
}
