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

#include <win32/ChatCommands.h>
#include <dcpp/core/header/format.h>
#include <dcpp/util/Util.h>
#include <win32/util/UiServices.h>
#include <win32/util/ShellActions.h>
#include <win32/forward.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/connection/ThrottleManager.h>
#include <dcpp/hash/HashManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/core/version.h>
#include <win32/frames/search/SearchFrame.h>
#include <win32/frames/settings/ACFrame.h>
#include <win32/MainWindow.h>
#include <win32/util/SystemStats.h>
#include <dcpp/core/io/File.h>
#include <dcpp/util/StatsTemplate.h>

#include <cstdlib>

namespace ChatCommands {

namespace {

#define LINE2 _T("-- https://dcplusplus.sourceforge.io <DC++ ") _T(VERSIONSTRING) _T(">")
const TCHAR
	*msgs[] = {
		_T("\r\n-- I'm a happy DC++ user. You could be happy too.\r\n") LINE2,
		_T("\r\n-- Neo-...what? Nope...never heard of it...\r\n") LINE2,
		_T("\r\n-- Evolution of species: Ape --> Man\r\n-- Evolution of science: \"The Earth is Flat\" --> \"The Earth is Round\"\r\n-- Evolution of DC: NMDC --> ADC\r\n") LINE2,
		_T("\r\n-- I share, therefore I am.\r\n") LINE2,
		_T("\r\n-- I came, I searched, I found...\r\n") LINE2,
		_T("\r\n-- I came, I shared, I sent...\r\n") LINE2,
		_T("\r\n-- I can fully configure the toolbar, can you?\r\n") LINE2,
		_T("\r\n-- I don't have to see any ads, do you?\r\n") LINE2,
		_T("\r\n-- My client supports passive-passive downloads, does yours?\r\n") LINE2,
		_T("\r\n-- I can refresh my opened file lists, can you?\r\n") LINE2,
		_T("\r\n-- I can get help for every part of GUI and settings in my client, can you?\r\n") LINE2,
		_T("\r\n-- My client automatically detects the connection, does yours?\r\n") LINE2,
		_T("\r\n-- My client keeps track of all the recent opened windows, does yours?\r\n") LINE2,
		_T("\r\n-- These addies are pretty annoying, aren't they? Get revenge by sending them yourself!\r\n") LINE2,
		_T("\r\n-- My client supports taskbar thumbnails and Aero Peek previews, does yours?\r\n") LINE2,
		_T("\r\n-- My client supports secure communication and transfers, does yours?\r\n") LINE2,
		_T("\r\n-- My client supports grouping favorite hubs, does yours?\r\n") LINE2,
		_T("\r\n-- My client supports segmented downloading, does yours?\r\n") LINE2,
		_T("\r\n-- My client supports browsing file lists, does yours?\r\n") LINE2 };

#define MSGS 19

static const map<tstring, tstring> cmdMap = {
	{_T("/stats [rtf] [preview], /sysinfo, /si"),	  T_("Sends client, system and library information in the BDC++ layout to this chat. Add rtf to send it as RTF0 (Markdown tables) where the chat supports that, or preview to display it locally without sending. /stats edit opens StatsTemplates.txt, where you can change the layout of every report; /stats reset restores the original layout and keeps your file as .bak.")},
	{_T("/netstat, /ns"),							  T_("Sends upload and download statistics: this session, lifetime totals, running transfers, speeds and ratio. Accepts rtf and preview like /stats.")},
	{_T("/diskinfo, /di"),							  T_("Sends every local drive, including removable ones, with free and total space. Accepts rtf and preview like /stats.")},
	{_T("/diskfree, /df"),							  T_("Sends the free and total space of the fixed drives on one line. Accepts rtf and preview like /stats.")},
	{_T("/uptime, /ut"),							  T_("Sends how long the client and Windows have been running. Accepts rtf and preview like /stats.")},
	{_T("/osinfo, /os"),							  T_("Sends the Windows version, processor, memory, drives, graphics adapters and screen size. Accepts rtf and preview like /stats.")},
	{_T("/cinfo, /ci"),								  T_("Sends the client's name, version, compiler and build date. Accepts rtf and preview like /stats.")},
	{_T("/libs"),									  T_("Sends the versions of the libraries the client uses. Accepts rtf and preview like /stats.")},
	{_T("/refresh"),								  T_("Manually refreshes DC++'s share list by going through the shared directories and adding new folders and files. DC++ automatically refreshes once an hour by default, and also refreshes after the list of shared directories is changed.")},
	{_T("/me"),										  T_("Speak as a third person.")},
	{_T("/slots #"),								  T_("Sets the current number of upload slots to the number you specify. If this is less than the current number of slots, no uploads are cancelled.")},
	{_T("/dslots #"),								  T_("Sets the current number of download slots to the number you specify. If this is less than the current number of slots, no downloads are cancelled.")},
	{_T("/search <string>"),						  T_("Opens a new search window with the specified search string. It does not automatically send the search.")},
	{_T("/clear [lines to keep]"),					  T_("Clears the current window of all text. Optionally, you can specify how many of the latest (most recent) lines should be kept.")},
	{_T("/dc++"),									  T_("Sends a random DC++ advertising message to the chat, including a link to the DC++ homepage and the version number.")},
	{_T("/away [message]"),							  T_("Sets Away status. New private message windows will be responded to, once, with the message you specified, or the default away message configured in the Personal information settings page.")},
	{_T("/back"),									  T_("Un-sets Away status.")},
	{_T("/lock"),									  T_("Locks DC++ until the lock password is entered. Set the password in Settings > Windows > Password lock.")},
	{_T("/d <search string>"),						  T_("Launches your default web browser to the DuckDuckGo search engine with the specified search.")},
	{_T("/g <search string>"),						  T_("Launches your default web browser to the Google search engine with the specified search.")},
	{_T("/imdb <imdb query>"),						  T_("Launches your default web browser to the Internet Movie Database (imdb) with the specified query.")},
	{_T("/rebuild"),								  T_("Rebuilds the hash database (HashStore.sqlite3), removing entries for files that are no longer shared, or old hashes for files that have since changed. This runs in the main DC++ thread, so the interface will freeze until the rebuild is finished.")},
	{_T("/log <status, system, downloads, uploads>"), T_("If no parameter is specified, it launches the log for the hub or private chat with the associated application in Windows. If one of the parameters is specified it opens that log file. The status log is available only in the hub frame.")},
	{_T("/help"),									  T_("Displays available commands. (The ones listed on this page.) Optionally, you can specify \"brief\" to have a brief listing.")},
	{_T("/u <url>"),								  T_("Launches your default web browser with the given URL.")},
	{_T("/f <search string>"),						  T_("Highlights the last occourrence of the specified search string in the chat window.")},
	{_T("/download #"),								  T_("Set the download speed limit in KiBs. Zero or omitted value disables the limit.")},
	{_T("/upload #""/upload #"),					  T_("Set the upload speed limit in KiBs. Zero or omitted value disables the limit.")},
	{_T("/close"),									  T_("Closes the current window.")},
	{_T("/about:config, /a:c, /ac"),				  T_("Opens the internal settings list debugging tool window.")}
};

struct ReportCommand {
	const TCHAR* command;
	const char* report;
};

// The commands of the statistics reports, with the shorter names BDC++ had.
const ReportCommand reportCommands[] = {
	{ _T("stats"), "stats" }, { _T("sysinfo"), "stats" }, { _T("si"), "stats" },
	{ _T("netstat"), "netstat" }, { _T("ns"), "netstat" },
	{ _T("diskinfo"), "diskinfo" }, { _T("di"), "diskinfo" },
	{ _T("diskfree"), "diskfree" }, { _T("df"), "diskfree" },
	{ _T("uptime"), "uptime" }, { _T("ut"), "uptime" },
	{ _T("osinfo"), "osinfo" }, { _T("os"), "osinfo" },
	{ _T("cinfo"), "cinfo" }, { _T("ci"), "cinfo" },
	{ _T("libs"), "libs" }
};

const char* reportOf(const tstring& cmd) {
	for(const auto& entry: reportCommands) {
		if(Util::stricmp(cmd.c_str(), entry.command) == 0) return entry.report;
	}
	return nullptr;
}

// /stats edit and /stats reset: the layout file is created when it is first wanted, so that there is
// something to edit, and a reset keeps what was there.
void manageStatsTemplates(bool reset, tstring& status) {
	const auto path = StatsTemplate::filePath();
	try {
		if(reset) {
			SystemStats::resetTemplates();
			status = str(TF_("The report layouts were reset. Your previous file was kept as %1%.bak") % Text::toT(path));
		} else {
			SystemStats::openTemplateFile();
			status = str(TF_("Opened %1%. Save it, and the next report uses it. /stats reset restores the original layouts.") %
				Text::toT(path));
		}
	} catch(const Exception& e) {
		status = str(TF_("The report layout file could not be written: %1%") % Text::toT(e.getError()));
	}
}

void handleReport(const char* report, const tstring& param, tstring& message, tstring& status, bool& richText) {
	bool rich = false, preview = false, edit = false, reset = false, understood = true;
	tstring::size_type pos = 0;
	while(pos < param.size()) {
		const auto begin = param.find_first_not_of(_T(" \t"), pos);
		if(begin == tstring::npos) break;
		auto end = param.find_first_of(_T(" \t"), begin);
		if(end == tstring::npos) end = param.size();
		const auto word = param.substr(begin, end - begin);
		if(Util::stricmp(word.c_str(), _T("rtf")) == 0) rich = true;
		else if(Util::stricmp(word.c_str(), _T("preview")) == 0) preview = true;
		else if(Util::stricmp(word.c_str(), _T("edit")) == 0) edit = true;
		else if(Util::stricmp(word.c_str(), _T("reset")) == 0) reset = true;
		else understood = false;
		pos = end;
	}
	// The layout file is shared by every report, so it is managed through the main one.
	const bool manage = edit || reset;
	if(!understood || (manage && (std::string(report) != "stats" || rich || preview || (edit && reset)))) {
		status = T_("Usage: /stats [rtf] [preview] - send the report, send it as RTF0, or show it locally. /stats edit changes the layout of the reports, /stats reset restores it. The other report commands (/netstat, /diskinfo, /diskfree, /uptime, /osinfo, /cinfo, /libs) take rtf and preview.");
		return;
	}
	if(manage) {
		manageStatsTemplates(reset, status);
		return;
	}

	const auto result = SystemStats::report(report, rich);
	const auto warning = Text::toT(result.warning);
	if(!result.ok) {
		status = warning.empty() ? T_("The report could not be made.") : warning;
		return;
	}
	const auto text = Text::toT(result.text);
	if(preview) {
		status = warning.empty() ? text : warning + _T("\r\n") + text;
		return;
	}
	message = text;
	richText = rich;
	status = warning; // goes after the report
}

} // namespace

tstring getDescriptiveCommands() {
	tstring ret;

	for(const auto& commands : cmdMap) {
		ret += _T("\r\n") + commands.first + _T("\r\n\t") + commands.second;
	}

	return ret;
}

tstring
	commands =
		_T("/stats [rtf] [preview], /netstat, /diskinfo, /diskfree, /uptime, /osinfo, /cinfo, /libs, ")
		_T("/refresh, /me <msg>, /slots #, /dslots #, /search <string>, /clear [lines to keep], /dc++, /away <msg>, /back, /lock, /d <searchstring>, /g <searchstring>, /imdb <imdbquery>, /rebuild, /log [type], /help [brief], /u <url>, /f <string>, /download [#], /upload [#], /close, /a[bout][:]c[onfig]");

bool checkCommand(tstring& cmd, tstring& param, tstring& message, tstring& status, bool& thirdPerson) {
	bool richText = false;
	const auto handled = checkCommand(cmd, param, message, status, thirdPerson, richText);
	if(richText) {
		message.clear();
		status = T_("RTF0 can't be sent from here.");
	}
	return handled;
}

bool checkCommand(tstring& cmd, tstring& param, tstring& message, tstring& status, bool& thirdPerson, bool& richText) {
	string::size_type i = cmd.find(' ');
	if(i != string::npos) {
		param = cmd.substr(i + 1);
		cmd = cmd.substr(1, i - 1);
	} else {
		cmd = cmd.substr(1);
	}

	if(const auto report = reportOf(cmd)) {
		handleReport(report, param, message, status, richText);
	} else if(Util::stricmp(cmd.c_str(), _T("log")) == 0) {
		if(Util::stricmp(param.c_str(), _T("system")) == 0) {
			ShellActions::openFile(Text::toT(Util::validateFileName(LogManager::getInstance()->getPath(LogManager::SYSTEM))));
		} else if(Util::stricmp(param.c_str(), _T("downloads")) == 0) {
			ShellActions::openFile(Text::toT(
				Util::validateFileName(LogManager::getInstance()->getPath(LogManager::DOWNLOAD))));
		} else if(Util::stricmp(param.c_str(), _T("uploads")) == 0) {
			ShellActions::openFile(Text::toT(Util::validateFileName(LogManager::getInstance()->getPath(LogManager::UPLOAD))));
		} else {
			return false;
		}
	} else if(Util::stricmp(cmd.c_str(), _T("me")) == 0) {
		message = param;
		thirdPerson = true;
	} else if(Util::stricmp(cmd.c_str(), _T("refresh")) == 0) {
		try {
			ShareManager::getInstance()->setDirty();
			ShareManager::getInstance()->refresh(true);
		} catch (const ShareException& e) {
			status = Text::toT(e.getError());
		}
	} else if(Util::stricmp(cmd.c_str(), _T("slots")) == 0) {
		int j = Util::toInt(Text::fromT(param));
		if(j > 0) {
			ThrottleManager::setSetting(ThrottleManager::getCurSetting(SettingsManager::SLOTS), j);
			status = T_("Slots set");
		} else {
			status = T_("Invalid number of slots");
		}
	} else if(Util::stricmp(cmd.c_str(), _T("dslots")) == 0) {
		int j = Util::toInt(Text::fromT(param));
		if(j >= 0) {
			SettingsManager::getInstance()->set(SettingsManager::DOWNLOAD_SLOTS, j);
			status = T_("Download slots set");
		} else {
			status = T_("Invalid number of slots");
		}
	} else if(Util::stricmp(cmd.c_str(), _T("search")) == 0) {
		if(!param.empty()) {
			SearchFrame::openWindow(UiServices::mainWindow->getTabView(), param, SearchManager::TYPE_ANY);
		} else {
			status = T_("Specify a search string");
		}
	} else if(Util::stricmp(cmd.c_str(), _T("dc++")) == 0) {
		message = msgs[GET_TICK() % MSGS];
	} else if(Util::stricmp(cmd.c_str(), _T("away")) == 0) {
		if(Util::getAway() && param.empty()) {
			Util::setAway(false);
			status = T_("Away mode off");
		} else {
			Util::setAway(true);
			Util::setAwayMessage(Text::fromT(param));
			auto awayMessage = Util::getAwayMessage();
			status = str(TF_("Away mode on: %1%") % (awayMessage.empty() ? T_("No away message") : Text::toT(awayMessage)));
		}
	} else if(Util::stricmp(cmd.c_str(), _T("back")) == 0) {
		Util::setAway(false);
		status = T_("Away mode off");
	} else if(Util::stricmp(cmd.c_str(), _T("lock")) == 0) {
		if(!MainWindow::hasLockPassword()) {
			status = T_("Set a lock password first, in Settings > Windows > Password lock");
		} else {
			// Lock once the chat has finished handling this command, so it can't take the focus back.
			UiServices::mainWindow->callAsync([] {
				if(UiServices::mainWindow) {
					UiServices::mainWindow->lock();
				}
			});
		}
	} else if(Util::stricmp(cmd.c_str(), _T("d")) == 0) {
		if(param.empty()) {
			status = T_("Specify a search string");
		} else {
			ShellActions::openLink(_T("https://www.duckduckgo.com/?q=") + Text::toT(Util::encodeURI(Text::fromT(param))));
		}
	} else if(Util::stricmp(cmd.c_str(), _T("g")) == 0) {
		if(param.empty()) {
			status = T_("Specify a search string");
		} else {
			ShellActions::openLink(_T("https://www.google.com/search?q=") + Text::toT(Util::encodeURI(Text::fromT(param))));
		}
	} else if(Util::stricmp(cmd.c_str(), _T("imdb")) == 0) {
		if(param.empty()) {
			status = T_("Specify a search string");
		} else {
			ShellActions::openLink(_T("https://www.imdb.com/find?q=") + Text::toT(Util::encodeURI(Text::fromT(param))));
		}
	} else if(Util::stricmp(cmd.c_str(), _T("u")) == 0) {
		if(param.empty()) {
			status = T_("Specify a URL");
		} else {
			ShellActions::openLink(Text::toT(Util::encodeURI(Text::fromT(param))));
		}
	} else if(Util::stricmp(cmd.c_str(), _T("rebuild")) == 0) {
		// A rebuild drops the hashes of files no scan has looked at since startup; while the share
		// is still being scanned, that would include files that are still shared.
		auto sm = ShareManager::getInstance();
		if(sm->isRefreshing() || !sm->isShareVerified()) {
			status = T_("The share is being refreshed; rebuild the hash database once the refresh has finished");
		} else {
			HashManager::getInstance()->rebuild();
		}
	} else if(Util::stricmp(cmd.c_str(), _T("upload")) == 0) {
		auto value = std::strtoll(Text::fromT(param).c_str(), nullptr, 10);
		if(value < 0 || value > ThrottleManager::MAX_LIMIT) {
			status = T_("Invalid speed value");
		} else {
			ThrottleManager::setSetting(ThrottleManager::getCurSetting(SettingsManager::MAX_UPLOAD_SPEED_MAIN), static_cast<int>(value));
			status = value ? str(TF_("Upload limit set to %1% KiB/s") % value) : T_("Upload limit disabled");
		}
	} else if(Util::stricmp(cmd.c_str(), _T("download")) == 0) {
		auto value = std::strtoll(Text::fromT(param).c_str(), nullptr, 10);
		if(value < 0 || value > ThrottleManager::MAX_LIMIT) {
			status = T_("Invalid speed value");
		} else {
			ThrottleManager::setSetting(ThrottleManager::getCurSetting(SettingsManager::MAX_DOWNLOAD_SPEED_MAIN), static_cast<int>(value));
			status = value ? str(TF_("Download limit set to %1% KiB/s") % value) : T_("Download limit disabled");
		}
	} else if(Util::stricmp(cmd.c_str(), _T("about:config")) == 0 || Util::stricmp(cmd.c_str(), _T("ac")) == 0 || Util::stricmp(cmd.c_str(), _T("a:c")) == 0) {
		ACFrame::openWindow(UiServices::mainWindow->getTabView());
	} else {
		return false;
	}

	return true;
}

} // namespace ChatCommands
