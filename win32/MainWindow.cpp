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
#include <dcpp/core/header/format.h>
#include <dcpp/user/HintedUser.h>
#include <dcpp/util/text/StringTokenizer.h>
#include <dcpp/util/Util.h>
#include <win32/util/UiServices.h>
#include <win32/util/AppAppearance.h>
#include <win32/util/ControlSeeds.h>
#include <win32/util/IconManager.h>
#include <win32/util/UiFonts.h>
#include <win32/components/KeyState.h>
#include <win32/dialog/FilePickers.h>
#include <win32/ChatText.h>
#include <win32/util/UserPresentation.h>
#include <win32/util/HelpService.h>
#include <win32/util/LinkActions.h>
#include <win32/Notifications.h>
#include <win32/util/ShellActions.h>
#include <win32/util/ShellIntegration.h>

#include <win32/MainWindow.h>

#include <dcpp/hub/Client.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/connectivity/ConnectivityManager.h>
#include <dcpp/transfer/download/Download.h>
#include <dcpp/transfer/download/DownloadManager.h>
#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/core/io/File.h>
#include <dcpp/core/geo/GeoManager.h>
#include <dcpp/connection/http/HttpManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/queue/QueueManager.h>
#include <dcpp/core/localization/ResourceManager.h>
#include <dcpp/core/classes/ScopedFunctor.h>
#include <dcpp/core/crypto/PasswordHash.h>
#include <dcpp/search/SearchManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/core/io/xml/SimpleXML.h>
#include <dcpp/connection/ThrottleManager.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/transfer/upload/UploadManager.h>
#include <dcpp/plugins/PluginManager.h>
#include <dcpp/private_chat/PrivateChatManager.h>
#include <dcpp/core/version.h>
#include <dcpp/recents/WindowInfo.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/modules/CoreSettings.h>
#include <dcpp/web/modules/SettingApi.h>

#include <dwt/Application.h>
#include <dwt/DWTException.h>
#include <dwt/util/win32/Dwm.h>
#include <dwt/util/win32/UxTheme.h>
#include <dwt/widgets/Button.h>
#include <dwt/widgets/Grid.h>
#include <dwt/widgets/ComboBox.h>
#include <dwt/widgets/Label.h>
#include <dwt/widgets/MessageBox.h>
#include <dwt/widgets/Notification.h>
#include <dwt/widgets/Rebar.h>
#include <dwt/widgets/Spinner.h>
#include <dwt/widgets/SplitterContainer.h>
#include <dwt/widgets/TextBox.h>
#include <dwt/widgets/ToolBar.h>

#include <win32/frames/settings/ACFrame.h>
#include <win32/frames/experimental/ExperimentalFrame.h>
#include <win32/dialog/AboutDlg.h>
#include <win32/frames/adl_search/ADLSearchFrame.h>
#include <win32/frames/bbs/BBSFrame.h>
#include <win32/CrashLogger.h>
#include <win32/frames/filelist/DirectoryListingFrame.h>
#include <win32/frames/favorites/FavHubsFrame.h>
#include <win32/frames/finished/FinishedDLFrame.h>
#include <win32/frames/finished/FinishedULFrame.h>
#include <win32/dialog/HashProgressDlg.h>
#include <win32/frames/hub/HubFrame.h>
#include <win32/frames/notepad/NotepadFrame.h>
#include <win32/dialog/ParamDlg.h>
#include <win32/plugins/PluginApiWin.h>
#include <win32/plugins/PluginInfoDlg.h>
#include <win32/frames/private_chat/PrivateFrame.h>
#include <win32/frames/private_transfer/PrivateSendDlg.h>
#include <win32/frames/hublist/PublicHubsFrame.h>
#include <win32/frames/queue/QueueFrame.h>
#include <win32/resource.h>
#include <win32/frames/search/SearchFrame.h>
#include <win32/settings/base/SettingsDialog.h>
#include <win32/SingleInstance.h>
#include <win32/frames/stats/StatsFrame.h>
#include <win32/frames/system/SystemFrame.h>
#include <win32/frames/text/TextFrame.h>
#include <win32/TransferView.h>
#include <win32/frames/private_chat/MessageOutboxDlg.h>
#include <win32/frames/users/UsersFrame.h>

#ifdef HAVE_HTMLHELP_H
#include <htmlhelp.h>
#endif
#include <wtsapi32.h>

using dwt::Container;
using dwt::Grid;
using dwt::GridInfo;
using dwt::Rebar;
using dwt::SplitterContainer;
using dwt::Spinner;
using dwt::ToolBar;

decltype(MainWindow::pluginCommands) MainWindow::pluginCommands;

static dwt::IconPtr mainIcon;
static dwt::IconPtr mainSmallIcon;

MainWindow::MainWindow() :
dwt::Window(0, dwt::NormalDispatcher::newClass<MainWindow>(mainIcon = IconManager::load(IDI_DCPP, 32), mainSmallIcon = IconManager::load(IDI_DCPP, 16))),
rebar(0),
paned(0),
transfers(0),
toolbar(0),
tabs(0),
tray_pm(false),
stopperThread(NULL),
lastUp(0),
lastDown(0),
lastTick(GET_TICK()),
lastGetShare(0),
away(false),
awayIdle(false),
fullSlots(false),
privateSendBlink(false),
privateSendOpen(false),
lockPanel(nullptr),
lockTitle(nullptr),
lockHint(nullptr),
lockPassword(nullptr),
lockButton(nullptr),
lockError(nullptr),
locked(false),
lockPending(false),
lockedRebar(false),
lockedStatus(false)
{
	// Project-owned links are intentionally not overridden by the upstream version.xml.
	links.homepage = _T("https://github.com/iceman50/DCPlusPlus-Experimental");
	links.bugs = _T("https://github.com/iceman50/DCPlusPlus-Experimental/issues");
	links.community = _T("https://www.dcbase.org/");
	links.pluginrepo = _T("https://dcplusplus.sourceforge.io/plugins/");


	initWindow();
	initTabs();
	initMenu();
	initToolbar();
	initStatusBar();
	initTransfers();
	initTray();

	addAccel(FCONTROL, '0', [this] { switchMenuBar(); });
	addAccel(FCONTROL, '1', [this] { switchToolbar(); });
	addAccel(FCONTROL, '2', [this] { switchTransfers(); });
	addAccel(FCONTROL, '3', [this] { switchStatus(); });
	addAccel(FCONTROL, 'D', [this] { QueueFrame::openWindow(getTabView()); });
	addAccel(FCONTROL, 'E', [this] { handleRefreshFileList(); });
	addAccel(FCONTROL, 'G', [this] { handleConnectFavHubGroup(); });
	addAccel(FCONTROL, 'H', [this] { FavHubsFrame::openWindow(getTabView()); });
	addAccel(FCONTROL, 'L', [this] { handleOpenFileList(); });
	addAccel(FCONTROL, 'N', [this] { NotepadFrame::openWindow(getTabView()); });
	addAccel(FCONTROL, 'O', [this] { SystemFrame::openWindow(getTabView()); });
	addAccel(FCONTROL, 'P', [this] { PublicHubsFrame::openWindow(getTabView()); });
	addAccel(FCONTROL, 'Q', [this] { handleQuickConnect(); });
	addAccel(FCONTROL, 'S', [this] { SearchFrame::openWindow(getTabView()); });
	addAccel(FCONTROL, 'U', [this] { UsersFrame::openWindow(getTabView()); });
	addAccel(FCONTROL, VK_F3, [this] { handleSettings(); });
	addAccel(0, VK_F5, [this] { handleRefreshFileList(); });
	initAccels();

	onActivate([this](bool active) { handleActivate(active); });
	onSized([this](const dwt::SizedEvent &se) { handleSized(se); });
	onHelp(&HelpService::help);

	updateStatus();
	setTimer(
		[this]() -> bool {
			if(closing())
				return false;
			updatePrivateSend();
			updateStatus();
			if(geoUpdater.poll())
				refreshGeo();
			return true;
		},
		1000, TIMER_STATUS);
	setTimer(
		[this]() -> bool {
			checkGeoUpdate();
			return true;
		},
		60 * 1000, TIMER_GEO);

	layout();

	for(auto& conn: conns) { conn = nullptr; }

	PrivateChatManager::getInstance()->setAcceptConnectionF([](const UserPtr& user) { return PrivateFrame::isOpen(user); });
	PrivateChatManager::getInstance()->addListener(this);
	HttpManager::getInstance()->addListener(this);
	LogManager::getInstance()->addListener(this);
	QueueManager::getInstance()->addListener(this);

	onClosing([this] { return handleClosing(); });

	onRaw([this](WPARAM w, LPARAM) { return handleActivateApp(w); }, dwt::Message(WM_ACTIVATEAPP));
	onRaw([this](WPARAM, LPARAM) { return handleEndSession(); }, dwt::Message(WM_ENDSESSION));
	onRaw([this](WPARAM, LPARAM l) { return handleCopyData(l); }, dwt::Message(WM_COPYDATA));
	onRaw([this](WPARAM, LPARAM) { return handleWhereAreYou(); }, dwt::Message(SingleInstance::WMU_WHERE_ARE_YOU));

	if(SETTING(ENABLE_TASKBAR_PREVIEW)) {
		// Register startup tabs once the shell is ready, and restore them (along
		// with the overlay) whenever Explorer recreates the taskbar button.
		UINT tbcMsg = ::RegisterWindowMessage(L"TaskbarButtonCreated");
		if(tbcMsg != WM_NULL) {
			::ChangeWindowMessageFilterEx(this->handle(), tbcMsg, 1, 0);
			onRaw([this](WPARAM, LPARAM) {
				tabs->taskbarButtonCreated();
				handleTaskbarOverlay();
				return 0;
			}, dwt::Message(tbcMsg));
		}
	}

	filterIter = dwt::Application::instance().addFilter([this](MSG &msg) { return filter(msg); });
	keyboardFilterIter = dwt::Application::instance().addKeyboardFilter([this](MSG& msg) { return filterLockedKeys(msg); });

	File::ensureDirectory(SETTING(LOG_DIRECTORY));

	TimerManager::getInstance()->start();

	conns[CONN_VERSION] = HttpManager::getInstance()->download("https://dcplusplus.sourceforge.io/version_exp.xml");

	try {
		ConnectivityManager::getInstance()->setup(true, true);
	} catch (const Exception& e) {
		showPortsError(e.getError());
	}

	// track when the computer is locked / unlocked.
	::WTSRegisterSessionNotification(handle(), NOTIFY_FOR_THIS_SESSION);
	onRaw([](WPARAM wParam, LPARAM) -> LRESULT {
		switch(wParam) {
		case WTS_SESSION_LOCK: if(SETTING(AWAY_COMP_LOCK)) Util::incAway(); break;
		case WTS_SESSION_UNLOCK: if(SETTING(AWAY_COMP_LOCK)) Util::decAway(); break;
		}
		return 0;
	}, dwt::Message(WM_WTSSESSION_CHANGE));
	onDestroy([this] { ::WTSUnRegisterSessionNotification(handle()); });

	{
		bool skipHubCon = KeyState::isShift();

		const auto& list = WindowManager::getInstance()->getList();

		for(auto& i: list) {
			auto id = i.getId();
			auto params = i.getParams();

			if(skipHubCon && id == WindowManager::hub())
				params["NoConnect"] = WindowParam(Util::emptyString);

			callAsync([this, id, params] { openWindow(id, params); });
		}
	}

	// Lock before the window first shows, and before anything opened from the command line can.
	if(SETTING(LOCK_ON_STARTUP)) {
		lock();
	}

	callAsync([this] { runUnlocked([this] { parseCommandLine(tstring(::GetCommandLine())); }); });

	// "Shut down" from the web API closes the window as the Exit menu does, so the exit confirmation and
	// the lock password still apply.
	web::WebServerManager::getInstance()->setShutdownF([this] { callAsync([this] { close(true); }); });
	// Hubs and the like belong to the windows, which use them on this thread; the web API changes them here too.
	web::WebServerManager::getInstance()->setCoreExecutor([this](std::function<void ()> f) { callAsync(std::move(f)); });
	// The settings the web API changes are applied as the settings window applies them (this runs on this thread).
	web::SettingApi::setCoreSettingsChanged([](unsigned effects) {
		if(effects & web::CoreSettings::EFFECT_CONNECTIVITY) {
			try {
				ConnectivityManager::getInstance()->setup(true, true);
			} catch(const Exception& e) {
				LogManager::getInstance()->message(e.getError(), LogMessage::SEV_ERROR, _("Application"));
			}
		}
		if(effects & web::CoreSettings::EFFECT_PROXY) {
			Socket::socksUpdated();
		}
		if(effects & web::CoreSettings::EFFECT_SHARE) {
			ShareManager::getInstance()->setDirty();
			ShareManager::getInstance()->refresh(true);
		}
		ClientManager::getInstance()->infoUpdated();
	});

	callAsync([this] {
		int cmdShow = dwt::Application::instance().getCmdShow();
		if(cmdShow == SW_SHOWDEFAULT || cmdShow == SW_SHOWNORMAL)
			cmdShow = SETTING(MAIN_WINDOW_STATE);

		int pos_x = SETTING(MAIN_WINDOW_POS_X);
		int pos_y = SETTING(MAIN_WINDOW_POS_Y);
		int size_x = SETTING(MAIN_WINDOW_SIZE_X);
		int size_y = SETTING(MAIN_WINDOW_SIZE_Y);
		if(pos_x != static_cast<int>(CW_USEDEFAULT) && pos_y != static_cast<int>(CW_USEDEFAULT) &&
			size_x != static_cast<int>(CW_USEDEFAULT) && size_y != static_cast<int>(CW_USEDEFAULT) &&
			size_x > 10 && size_y > 10)
		{
			WINDOWPLACEMENT wp = { sizeof(WINDOWPLACEMENT) };
			wp.showCmd = cmdShow;
			wp.rcNormalPosition = dwt::Rectangle(pos_x, pos_y, size_x, size_y);
			::SetWindowPlacement(handle(), &wp);
		} else {
			/* invalid pos / size values; just show the window (Windows will have decided a
			position for the window by itself). */
			::ShowWindow(handle(), cmdShow);
		}

		handleActivate(true); //Now as it is already visible, set the proper focus for the active restored window.

		if(cmdShow == SW_MINIMIZE || cmdShow == SW_SHOWMINIMIZED || cmdShow == SW_SHOWMINNOACTIVE)
			handleMinimized();
	});

	if(SETTING(NICK).empty()) {
		callAsync([this] {
			SystemFrame::openWindow(getTabView(), false, false);

			HelpService::helpId(this, IDH_GET_STARTED);
			handleSettings();
		});
	}

	PluginManager::getInstance()->runHook(HOOK_UI_CREATED, handle(), NULL);

	if(SETTING(SETTINGS_SAVE_INTERVAL) > 0)
		setSaveTimer();

	handleTaskbarOverlay();
}

void MainWindow::initWindow() {
	// Create main window
	dcdebug("initWindow\n");

	Seed cs(_T(FULL_APPNAME) _T(" ") _T(VERSIONSTRING) _T(" ") + Text::toT(buildLabel));

	cs.style &= ~WS_VISIBLE;
	cs.exStyle |= WS_EX_APPWINDOW;
	if (ResourceManager::getInstance()->isRTL())
		cs.exStyle |= WS_EX_RTLREADING;

	create(cs);

	setHelpId(IDH_MAIN);

	rebar = addChild(Rebar::Seed());

	paned = addChild(SplitterContainer::Seed(SETTING(TRANSFERS_PANED_POS), true));
}

void MainWindow::initMenu() {
	dcdebug("initMenu\n");

	{
		Menu::Seed cs = ControlSeeds::menu;
		cs.popup = false;
		mainMenu = addChild(cs);
	}

	{
		auto file = mainMenu->appendPopup(T_("&File"));

		file->appendItem(T_("&Quick connect...\tCtrl+Q"), [this] { handleQuickConnect(); }, IconManager::menuIcon(IDI_HUB));
		file->appendItem(T_("Connect to a favorite hub &group...\tCtrl+G"), [this] { handleConnectFavHubGroup(); }, IconManager::menuIcon(IDI_FAVORITE_HUBS));
		file->appendSeparator();

		file->appendItem(T_("&Reconnect\tCtrl+R"), [this] { handleReconnect(); }, IconManager::menuIcon(IDI_RECONNECT));
		file->appendSeparator();

		file->appendItem(T_("Open file list...\tCtrl+L"), [this] { handleOpenFileList(); }, IconManager::menuIcon(IDI_OPEN_FILE_LIST));
		file->appendItem(T_("Open own list"), [this] { DirectoryListingFrame::openOwnList(getTabView()); }, IconManager::menuIcon(IDI_OPEN_OWN_FILE_LIST));
		file->appendItem(T_("Match downloaded lists"), [this] { handleMatchAll(); });
		file->appendItem(T_("Refresh file list\tF5"), [this] { handleRefreshFileList(); }, IconManager::menuIcon(IDI_REFRESH));
		file->appendSeparator();

		file->appendItem(T_("Open downloads directory"), [this] { handleOpenDownloadsDir(); }, IconManager::menuIcon(IDI_OPEN_DL_DIR));
		file->appendItem(T_("Open crash log"), [this] { TextFrame::openWindow(getTabView(), Text::fromT(CrashLogger::getPath())); });
		file->appendSeparator();

		file->appendItem(T_("Settings\tCtrl+F3"), [this] { handleSettings(); }, IconManager::menuIcon(IDI_SETTINGS));
		file->appendSeparator();

		file->appendItem(T_("GeoIP database update"), [this] { updateGeo(); });
		file->appendSeparator();

		pluginMenu = file->appendPopup(T_("Plugins"), IconManager::menuIcon(IDI_PLUGINS));
		addPluginCommands(pluginMenu);
		file->appendSeparator();

		file->appendItem(T_("E&xit\tAlt+F4"), [this] { close(true); }, IconManager::menuIcon(IDI_EXIT));
	}

	{
		viewMenu = mainMenu->appendPopup(T_("&View"));
		viewMenu->appendItem(T_("Message outbox..."), [this] { MessageOutboxDlg(this).run(); }, IconManager::menuIcon(IDI_TRAY_PM));

		viewIndexes[PublicHubsFrame::id] = viewMenu->appendItem(T_("&Public Hubs\tCtrl+P"),
			[this] { PublicHubsFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_PUBLICHUBS));
		viewIndexes[FavHubsFrame::id] = viewMenu->appendItem(T_("&Favorite Hubs\tCtrl+H"),
			[this] { FavHubsFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_FAVORITE_HUBS));
		viewIndexes[UsersFrame::id] = viewMenu->appendItem(T_("&Users\tCtrl+U"),
			[this] { UsersFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_USERS));
		viewMenu->appendSeparator();
		viewIndexes[QueueFrame::id] = viewMenu->appendItem(T_("&Download Queue\tCtrl+D"),
			[this] { QueueFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_QUEUE));
		viewIndexes[FinishedDLFrame::id] = viewMenu->appendItem(T_("Finished Downloads"),
			[this] { FinishedDLFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_FINISHED_DL));
		viewIndexes[FinishedULFrame::id] = viewMenu->appendItem(T_("Finished Uploads"),
			[this] { FinishedULFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_FINISHED_UL));
		viewMenu->appendSeparator();
		viewMenu->appendItem(T_("&Search\tCtrl+S"), [this] { SearchFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_SEARCH));
		viewIndexes[ADLSearchFrame::id] = viewMenu->appendItem(T_("ADL Search"),
			[this] { ADLSearchFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_ADLSEARCH));
		viewMenu->appendSeparator();
		viewIndexes[NotepadFrame::id] = viewMenu->appendItem(T_("&Notepad\tCtrl+N"),
			[this] { NotepadFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_NOTEPAD));
		viewIndexes[SystemFrame::id] = viewMenu->appendItem(T_("System Log\tCtrl+O"),
			[this] { SystemFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_LOGS));
		viewIndexes[StatsFrame::id] = viewMenu->appendItem(T_("Network Statistics"),
			[this] { StatsFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_NET_STATS));
		viewIndexes[ExperimentalFrame::id] = viewMenu->appendItem(T_("E&xperimental"),
			[this] { ExperimentalFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_EXPERT));
#ifdef DEBUG
		viewIndexes[ACFrame::id] = viewMenu->appendItem(T_("About:config"),
			[this] { ACFrame::openWindow(getTabView()); }, IconManager::menuIcon(IDI_DCPP));
#endif

		viewMenu->appendItem(T_("Indexing progress"), [this] { handleHashProgress(); }, IconManager::menuIcon(IDI_INDEXING));
		viewMenu->appendSeparator();
		viewIndexes["Menu"] = viewMenu->appendItem(T_("Menu bar\tCtrl+0"), [this] { switchMenuBar(); });
		viewIndexes["Toolbar"] = viewMenu->appendItem(T_("Toolbar\tCtrl+1"), [this] { switchToolbar(); });
		viewIndexes["Transfers"] = viewMenu->appendItem(T_("Transfer view\tCtrl+2"), [this] { switchTransfers(); });
		viewIndexes["Status"] = viewMenu->appendItem(T_("Status bar\tCtrl+3"), [this] { switchStatus(); });
	}

	{
		auto window = mainMenu->appendPopup(T_("&Window"));

		window->appendItem(T_("Reconnect disconnected hubs"), &HubFrame::reconnectDisconnected, IconManager::menuIcon(IDI_RECONNECT));
		window->appendSeparator();
		
		window->appendItem(T_("Close all hubs"), [] { HubFrame::closeAll(false); }, IconManager::menuIcon(IDI_HUB));
		window->appendItem(T_("Close disconnected hubs"), [] { HubFrame::closeAll(true); }, IconManager::menuIcon(IDI_HUB_OFF));
		window->appendItem(T_("Close all hubs of a favorite group"), [this] { handleCloseFavGroup(false); }, IconManager::menuIcon(IDI_FAVORITE_HUBS));
		window->appendItem(T_("Close hubs not in a favorite group"), [this] { handleCloseFavGroup(true); }, IconManager::menuIcon(IDI_FAVORITE_HUBS));
		window->appendSeparator();

		window->appendItem(T_("Close all PM windows"), [] { PrivateFrame::closeAll(false); }, IconManager::menuIcon(IDI_PRIVATE));
		window->appendItem(T_("Close all offline PM windows"), [] { PrivateFrame::closeAll(true); }, IconManager::menuIcon(IDI_PRIVATE_OFF));
		window->appendSeparator();

		window->appendItem(T_("Close all file list windows"), &DirectoryListingFrame::closeAll, IconManager::menuIcon(IDI_DIRECTORY));
		window->appendSeparator();

		window->appendItem(T_("Close all search windows"), &SearchFrame::closeAll, IconManager::menuIcon(IDI_SEARCH));
	}

	{
		auto help = mainMenu->appendPopup(T_("&Help"));

		help->appendItem(T_("Help &Contents\tF1"), [this] { HelpService::helpId(this, IDH_INDEX); }, IconManager::menuIcon(IDI_HELP));
		help->appendItem(T_("Get started"), [this] { HelpService::helpId(this, IDH_GET_STARTED); }, IconManager::menuIcon(IDI_GET_STARTED));
		help->appendSeparator();
		help->appendItem(T_("Change Log"), [this] { HelpService::helpId(this, IDH_CHANGELOG); }, IconManager::menuIcon(IDI_CHANGELOG));
		help->appendItem(T_("About DC++"), [this] { handleAbout(); }, IconManager::menuIcon(IDI_DCPP));
		help->appendSeparator();

		help = help->appendPopup(T_("Links"), IconManager::menuIcon(IDI_LINKS));
		help->appendItem(T_("Homepage"), [this] { ShellActions::openLink(links.homepage); });
		help->appendItem(T_("Report a bug"), [this] { ShellActions::openLink(links.bugs); });
		help->appendItem(T_("DC Network Foundation community"), [this] { ShellActions::openLink(links.community); });
		help->appendItem(T_("Plugin repository"), [this] { ShellActions::openLink(links.pluginrepo); });
	}

	mainMenu->setMenu();

	if(SETTING(SHOW_MENU_BAR)) {
		viewMenu->checkItem(viewIndexes["Menu"], true);
	} else {
		setMenuBar(nullptr);
	}

	// hide the temporary menu bar on WM_EXITMENULOOP
	onRaw([this](WPARAM wParam, LPARAM) -> LRESULT {
		if(!wParam && !SETTING(SHOW_MENU_BAR) && ::GetMenu(handle())) {
			setMenuBar(nullptr);
		}
		return 0;
	}, dwt::Message(WM_EXITMENULOOP));
}

void MainWindow::initToolbar() {
	if(!SETTING(SHOW_TOOLBAR))
		return;

	dcdebug("initToolbar\n");
	toolbar = addChild(ToolBar::Seed());

	toolbar->addButton(PublicHubsFrame::id, IconManager::toolbarIcon(IDI_PUBLICHUBS), 0, T_("Public Hubs"), false,
		IDH_TOOLBAR_PUBLIC_HUBS, [this] { PublicHubsFrame::openWindow(getTabView()); });
	toolbar->addButton("Reconnect", IconManager::toolbarIcon(IDI_RECONNECT), 0, T_("Reconnect"), false,
		IDH_TOOLBAR_RECONNECT, [this] { handleReconnect(); });
	toolbar->addButton(FavHubsFrame::id, IconManager::toolbarIcon(IDI_FAVORITE_HUBS), 0, T_("Favorite Hubs"), false,
		IDH_TOOLBAR_FAVORITE_HUBS, [this] { FavHubsFrame::openWindow(getTabView()); },
		[this](const dwt::ScreenCoordinate& pt) { handleFavHubsDropDown(pt); });
	toolbar->addButton(UsersFrame::id, IconManager::toolbarIcon(IDI_USERS), 0, T_("Users"), false,
		IDH_TOOLBAR_USERS, [this] { UsersFrame::openWindow(getTabView()); });
	toolbar->addButton(QueueFrame::id, IconManager::toolbarIcon(IDI_QUEUE), 0, T_("Download Queue"), false,
		IDH_TOOLBAR_QUEUE, [this] { QueueFrame::openWindow(getTabView()); });
	toolbar->addButton(FinishedDLFrame::id, IconManager::toolbarIcon(IDI_FINISHED_DL), 0, T_("Finished Downloads"), false,
		IDH_TOOLBAR_FINISHED_DL, [this] { FinishedDLFrame::openWindow(getTabView()); });
	toolbar->addButton(FinishedULFrame::id, IconManager::toolbarIcon(IDI_FINISHED_UL), 0, T_("Finished Uploads"), false,
		IDH_TOOLBAR_FINISHED_UL, [this] { FinishedULFrame::openWindow(getTabView()); });
	toolbar->addButton(SearchFrame::id, IconManager::toolbarIcon(IDI_SEARCH), 0, T_("Search"), false,
		IDH_TOOLBAR_SEARCH, [this] { SearchFrame::openWindow(getTabView()); });
	toolbar->addButton(ADLSearchFrame::id, IconManager::toolbarIcon(IDI_ADLSEARCH), 0, T_("ADL Search"), false,
		IDH_TOOLBAR_ADL_SEARCH, [this] { ADLSearchFrame::openWindow(getTabView()); });
	toolbar->addButton(StatsFrame::id, IconManager::toolbarIcon(IDI_NET_STATS), 0, T_("Network Statistics"), false,
		IDH_TOOLBAR_NET_STATS, [this] { StatsFrame::openWindow(getTabView()); });
	toolbar->addButton("OpenDlDir", IconManager::toolbarIcon(IDI_OPEN_DL_DIR), 0, T_("Open downloads directory"), false,
		IDH_TOOLBAR_DOWNLOADS_DIR, [this] { handleOpenDownloadsDir(); });
	toolbar->addButton("OpenFL", IconManager::toolbarIcon(IDI_OPEN_FILE_LIST), 0, T_("Open file list..."), false,
		IDH_TOOLBAR_FILE_LIST, [this] { handleOpenFileList(); });
	toolbar->addButton("OpenOwnFL", IconManager::toolbarIcon(IDI_OPEN_OWN_FILE_LIST), 0, T_("Open own list"), false,
		IDH_TOOLBAR_OWN_FILE_LIST, [this] { DirectoryListingFrame::openOwnList(getTabView()); });
	toolbar->addButton("Recents", IconManager::toolbarIcon(IDI_RECENTS), 0, T_("Recent windows"), false,
		IDH_TOOLBAR_RECENT, nullptr, [this](const dwt::ScreenCoordinate& pt) { handleRecent(pt); });
	toolbar->addButton("Settings", IconManager::toolbarIcon(IDI_SETTINGS), 0, T_("Settings"), false,
		IDH_TOOLBAR_SETTINGS, [this] { handleSettings(); });
	toolbar->addButton(NotepadFrame::id, IconManager::toolbarIcon(IDI_NOTEPAD), 0, T_("Notepad"), false,
		IDH_TOOLBAR_NOTEPAD, [this] { NotepadFrame::openWindow(getTabView()); });
	toolbar->addButton("Refresh", IconManager::toolbarIcon(IDI_REFRESH), 0, T_("Refresh file list"), false,
		IDH_TOOLBAR_REFRESH, [this] { handleRefreshFileList(); });
	toolbar->addButton("Plugins", IconManager::toolbarIcon(IDI_PLUGINS), 0, T_("Plugins"), false,
		IDH_TOOLBAR_PLUGINS, [this] { handlePluginSettings(); },
		[this](const dwt::ScreenCoordinate& pt) { handlePlugins(pt); });
	toolbar->addButton("CSHelp", IconManager::toolbarIcon(IDI_WHATS_THIS), 0, T_("What's This?"), false,
		IDH_TOOLBAR_WHATS_THIS, [this] { handleWhatsThis(); });

	if(SettingsManager::getInstance()->isDefault(SettingsManager::TOOLBAR)) {
		// gotta create a default layout for the toolbar
		const string comma(",");
		SettingsManager::getInstance()->setDefault(SettingsManager::TOOLBAR,
			PublicHubsFrame::id + comma +
			comma +
			"Reconnect" + comma +
			FavHubsFrame::id + comma +
			UsersFrame::id + comma +
			comma +
			QueueFrame::id + comma +
			FinishedDLFrame::id + comma +
			FinishedULFrame::id + comma +
			comma +
			SearchFrame::id + comma +
			ADLSearchFrame::id + comma +
			comma +
			StatsFrame::id + comma +
			comma +
			"OpenDlDir" + comma +
			"OpenFL" + comma +
			"OpenOwnFL" + comma +
			"Refresh" + comma +
			comma +
			"Recents" + comma +
			comma +
			"Settings" + comma +
			NotepadFrame::id + comma +
			comma +
			"Plugins" + comma +
			comma +
			"CSHelp");
	}
	toolbar->setLayout(StringTokenizer<string>(SETTING(TOOLBAR), ',').getTokens());
	toolbar->onCustomized([this] { handleToolbarCustomized(); });
	toolbar->onCustomizeHelp([this] { HelpService::helpId(toolbar, IDH_CUSTOMIZE_TB); });
	toolbar->onContextMenu([this](const dwt::ScreenCoordinate &sc) { return handleToolbarContextMenu(sc); });

	toolbar->onHelp(&HelpService::help);

	rebar->add(toolbar);
	initThemeSelector();

	viewMenu->checkItem(viewIndexes["Toolbar"], true);
}

void MainWindow::initThemeSelector() {
	// Keep the caption and dropdown in one child window. The rebar only lays
	// out the band; it does not paint a separate native caption around the combo.
	themeBand = dwt::WidgetCreator<dwt::Grid>::create(rebar, dwt::Grid::Seed(1, 2));
	themeBand->setSpacing(themeBand->scale(3));
	themeBand->row(0).mode = dwt::GridInfo::FILL;
	themeBand->column(1) = dwt::GridInfo(200, dwt::GridInfo::STATIC);
	themeBand->column(1).align = dwt::GridInfo::STRETCH;
	auto label = themeBand->addChild(dwt::Label::Seed(T_("Theme")));
	label->setFont(UiFonts::font);
	// Without a palette the rebar draws its visual style's background, which is not the
	// dialog color the band and its caption would otherwise fill themselves with (a gray
	// block around "Theme" on a white toolbar). A palette paints both in its own color.
	const auto native = [] { return !dwt::Application::instance().getAppearance().isManual(); };
	themeBand->addCallback(dwt::Message(WM_ERASEBKGND), [this, native](const MSG& msg, LRESULT& ret) {
		if(!native() || !msg.wParam) return false;
		dwt::util::win32::uxtheme::drawThemeParentBackground(themeBand->handle(), reinterpret_cast<HDC>(msg.wParam), nullptr);
		ret = TRUE;
		return true;
	});
	// dwt passes WM_CTLCOLORSTATIC on to the label as WM_CTLCOLOR.
	label->addCallback(dwt::Message(WM_CTLCOLOR), [label, native](const MSG& msg, LRESULT& ret) {
		if(!native() || !msg.wParam) return false;
		const auto dc = reinterpret_cast<HDC>(msg.wParam);
		// The band's erase handler above passes this on to the rebar.
		dwt::util::win32::uxtheme::drawThemeParentBackground(label->handle(), dc, nullptr);
		::SetBkMode(dc, TRANSPARENT);
		::SetTextColor(dc, ::GetSysColor(COLOR_BTNTEXT));
		ret = reinterpret_cast<LRESULT>(::GetStockObject(NULL_BRUSH));
		return true;
	});
	themeSelector = themeBand->addChild(ControlSeeds::comboBox);
	themeSelector->setAccessibleName(T_("Theme"));
	const auto updateSelectorColors = [combo = themeSelector] {
		const auto& appearance = dwt::Application::instance().getAppearance();
		if(appearance.isManual()) {
			const auto& palette = appearance.getPalette();
			combo->setColor(palette.text, palette.background);
		} else {
			combo->clearColor();
		}
		combo->redraw();
	};
	themeSelector->onCommand(updateSelectorColors, ID_UPDATECOLOR);
	updateSelectorColors();
	reloadThemes();
	themeBand->row(0).size = themeSelector->getPreferredSize().y;
	themeSelector->sendMessage(CB_SETMINVISIBLE, 12);
	themeSelector->sendMessage(CB_SETDROPPEDWIDTH, themeSelector->getPreferredSize().x);
	themeSelector->onSelectionChanged([this] {
		const auto selected = themeSelector->getSelected();
		if(selected < 0 || static_cast<size_t>(selected) >= themePresets.size()) return;
		const auto theme = themePresets[selected];
		// Let the native dropdown close before refreshing its colors and font.
		callAsync([this, theme] { if(!closing()) applyTheme(theme); });
	});
	rebar->add(themeBand, RBBS_NOGRIPPER);
	themeBand->layout();
}

void MainWindow::reloadThemes() {
	if(!themeSelector) return;
	themePresets = ThemeManager::getThemes();
	themeSelector->clear();
	int selected = static_cast<int>(themePresets.size());
	for(size_t i = 0; i < themePresets.size(); ++i) {
		themeSelector->addValue(themePresets[i].name);
		if(selected == static_cast<int>(themePresets.size()) && ThemeManager::isCurrent(themePresets[i]))
			selected = static_cast<int>(i);
	}
	themeSelector->addValue(T_("Custom / current settings"));
	themeSelector->setSelected(selected);
}

void MainWindow::applyTheme(const ThemeManager::Theme& theme) {
	if(ThemeManager::isCurrent(theme)) return;
	const auto previousFont = SETTING(MAIN_FONT);
	const auto previousUploadFont = SETTING(UPLOAD_FONT);
	const auto previousDownloadFont = SETTING(DOWNLOAD_FONT);
	ThemeManager::apply(theme);
	refreshAppearance(previousFont, previousUploadFont, previousDownloadFont);
	SettingsManager::getInstance()->save();
	ExperimentalFrame::settingsChanged();
}

void MainWindow::initStatusBar() {
	if(!SETTING(SHOW_STATUSBAR))
		return;

	dcdebug("initStatusBar\n");
	initStatus(true);

	updateAwayStatus();

	/// @todo set to resizedrag width really
	status->setSize(STATUS_DUMMY, 32);
	status->setIcon(STATUS_PRIVATE_SEND, IconManager::statusIcon(IDI_FILE));
	status->setToolTip(STATUS_PRIVATE_SEND, T_("No pending private files"));
	status->onClicked(STATUS_PRIVATE_SEND, [this] { handlePrivateSend(); });

	status->setIcon(STATUS_COUNTS, IconManager::statusIcon(IDI_HUB));
	status->setIcon(STATUS_SLOTS, IconManager::statusIcon(IDI_SLOTS));
	{
		dwt::IconPtr icon_Files(IconManager::statusIcon(IDI_FILE));
		dwt::IconPtr icon_Shared(IconManager::statusIcon(IDI_UP));
		status->setIcon(STATUS_SHARE_SIZE, icon_Shared);
		status->setIcon(STATUS_FILES_SHARED, icon_Files);
	}

	{
		dwt::IconPtr icon_DL(IconManager::statusIcon(IDI_DOWNLOAD));
		dwt::IconPtr icon_UL(IconManager::statusIcon(IDI_UPLOAD));
		status->setIcon(STATUS_DOWN_TOTAL, icon_DL);
		status->setIcon(STATUS_UP_TOTAL, icon_UL);
		status->setIcon(STATUS_DOWN_DIFF, icon_DL);
		status->setIcon(STATUS_UP_DIFF, icon_UL);
	}
	status->setIcon(STATUS_DOWN_LIMIT, IconManager::statusIcon(IDI_DLIMIT));
	status->setIcon(STATUS_UP_LIMIT, IconManager::statusIcon(IDI_ULIMIT));

	{
		auto f = [this] { handleSlotsMenu(); };
		status->onClicked(STATUS_SLOTS, f);
		status->onRightClicked(STATUS_SLOTS, f);
	}

	{
		auto f = [this] { handleLimiterMenu(false); };
		status->onClicked(STATUS_DOWN_LIMIT, f);
		status->onRightClicked(STATUS_DOWN_LIMIT, f);
	}
	{
		auto f = [this] { handleLimiterMenu(true); };
		status->onClicked(STATUS_UP_LIMIT, f);
		status->onRightClicked(STATUS_UP_LIMIT, f);
	}

	status->onDblClicked(STATUS_STATUS, [] {
		ShellActions::openFile(Text::toT(Util::validateFileName(LogManager::getInstance()->getPath(LogManager::SYSTEM))));
	});

	status->onDblClicked(STATUS_AWAY, &Util::switchAway);

	{
		auto f = [this] { StatsFrame::openWindow(getTabView(), false); };
		status->onDblClicked(STATUS_DOWN_TOTAL, f);
		status->onDblClicked(STATUS_UP_TOTAL, f);
		status->onDblClicked(STATUS_DOWN_DIFF, f);
		status->onDblClicked(STATUS_UP_DIFF, f);
	}

	status->setHelpId(STATUS_STATUS, IDH_MAIN_STATUS);
	status->setHelpId(STATUS_AWAY, IDH_MAIN_AWAY);
	status->setHelpId(STATUS_COUNTS, IDH_MAIN_HUBS);
	status->setHelpId(STATUS_SLOTS, IDH_MAIN_SLOTS);
	status->setHelpId(STATUS_SHARE_SIZE, IDH_MAIN_SHARE_SIZE);
	status->setHelpId(STATUS_FILES_SHARED, IDH_MAIN_FILES_SHARED);
	status->setHelpId(STATUS_DOWN_TOTAL, IDH_MAIN_DOWN_TOTAL);
	status->setHelpId(STATUS_UP_TOTAL, IDH_MAIN_UP_TOTAL);
	status->setHelpId(STATUS_DOWN_DIFF, IDH_MAIN_DOWN_DIFF);
	status->setHelpId(STATUS_UP_DIFF, IDH_MAIN_UP_DIFF);
	status->setHelpId(STATUS_DOWN_LIMIT, IDH_MAIN_DOWN_LIMIT);
	status->setHelpId(STATUS_UP_LIMIT, IDH_MAIN_UP_LIMIT);

	viewMenu->checkItem(viewIndexes["Status"], true);
}

void MainWindow::initTabs() {
	dcdebug("initTabs\n");
	TabView::Seed seed = ControlSeeds::tabs;
	seed.widthConfig = SETTING(TAB_WIDTH);
	if(SETTING(TAB_STYLE) & SettingsManager::TAB_STYLE_OD) {
		if(SETTING(TAB_STYLE) & SettingsManager::TAB_STYLE_BROWSER)
			seed.tabStyle = TabView::Seed::WinBrowser;
	} else {
		seed.style &= ~TCS_OWNERDRAWFIXED;
		seed.widthConfig = (seed.widthConfig - 100) / 9; // max width to max chars
	}
	if(SETTING(TAB_STYLE) & SettingsManager::TAB_STYLE_BUTTONS)
		seed.style |= TCS_BUTTONS;
	seed.closeIcon = IconManager::tabIcon(IDI_EXIT);
	seed.toggleActive = SETTING(TOGGLE_ACTIVE_WINDOW);
	seed.ctrlTab = true;
	tabs = paned->addChild(seed);
	if(SETTING(ENABLE_TASKBAR_PREVIEW))
		tabs->initTaskbar(this);
	tabs->onTitleChanged([this](const tstring &title) { handleTabsTitleChanged(title); });
	tabs->onHelp(&HelpService::help);
}

void MainWindow::initTransfers() {
	if(!SETTING(SHOW_TRANSFERVIEW))
		return;

	dcdebug("initTransfers\n");
	transfers = new TransferView(paned, getTabView());

	viewMenu->checkItem(viewIndexes["Transfers"], true);
}

void MainWindow::initTray() {
	dcdebug("initTray\n");
	notifier = addChild(dwt::Notification::Seed(mainSmallIcon));
	notifier->onContextMenu([this] { handleTrayContextMenu(); });
	notifier->onIconClicked([this] { handleTrayClicked(); });
	notifier->onIconDbClicked([this] { handleRestore(); });
	notifier->onUpdateTip([this] { handleTrayUpdate(); });
	if(SETTING(ALWAYS_TRAY)) {
		notifier->setVisible(true);
	}
}

bool MainWindow::filter(MSG& msg) {
	if((msg.message == WM_SYSKEYDOWN || msg.message == WM_KEYDOWN) && (msg.wParam == VK_MENU || msg.wParam == VK_F10) &&
		!SETTING(SHOW_MENU_BAR) && !::GetMenu(handle()) && !isShiftPressed())
	{
		// show the temporary menu bar when pressing Alt or F10
		setMenuBar(mainMenu->handle());

	} else if((msg.message == WM_KEYUP || msg.message == WM_SYSKEYUP) && (msg.wParam == VK_MENU || msg.wParam == VK_F10)  &&
		!SETTING(SHOW_MENU_BAR) && ::GetMenu(handle()))
	{
		// hide the temporary menu bar if when releasing Alt or F10, the menu bar isn't focused
		callAsync([this] {
			if(!isMenuBarFocused()) {
				setMenuBar(nullptr);
			}
		});
	}

	if(tabs && tabs->filter(msg)) {
		return true;
	}

#ifdef HAVE_HTMLHELP_H
	if(::HtmlHelp(NULL, NULL, HH_PRETRANSLATEMESSAGE, reinterpret_cast<DWORD_PTR>(&msg))) {
		return true;
	}
#endif

	Container* active = getTabView()->getActive();
	if(active) {
		if(::IsDialogMessage( active->handle(), & msg )) {
			return true;
		}
	}

	return false;
}

void MainWindow::addPluginCommand(const string& guid, const tstring& text, function<void ()> command, const tstring& icon) {
	pluginCommands[guid][text] = make_pair(command, icon);

	if(UiServices::mainWindow && !UiServices::mainWindow->closing()) {
		UiServices::mainWindow->refreshPluginMenu();
	}
}

void MainWindow::removePluginCommand(const string& guid, const tstring& text) {
	auto commandIt = pluginCommands.find(guid);
	if(commandIt == pluginCommands.end()) { return; }
	auto& commands = commandIt->second;

	auto i = commands.find(text);
	if(i == commands.end()) { return; }
	commands.erase(i);

	if(commands.empty()) {
		pluginCommands.erase(commandIt);
	}

	if(UiServices::mainWindow && !UiServices::mainWindow->closing()) {
		UiServices::mainWindow->refreshPluginMenu();
	}
}

void MainWindow::refreshPluginMenu() {
	pluginMenu->clear();
	addPluginCommands(pluginMenu);
}

void MainWindow::addPluginCommands(Menu* menu) {
	menu->appendItem(T_("Add"), [this] { PluginUtils::addPlugin(this); });
	menu->appendItem(T_("Configure"), [this] { handlePluginSettings(); });

	const auto plugins = PluginManager::getInstance()->getPluginList();
	if(!plugins.empty()) {
		menu->appendSeparator();
	}

	for(auto& guid: plugins) {
		const auto enabled = PluginManager::getInstance()->isLoaded(guid);
		const auto plugin = PluginManager::getInstance()->getPlugin(guid);
		const auto name = Text::toT(plugin.name + (enabled && !plugin.enabled ? " (disabled after restart)" : ""));

		auto sub = menu->appendPopup(name, IconManager::menuIcon(enabled ? IDI_GREEN_BALL : IDI_RED_BALL), false);
		sub->setTitle(name); // don't want the enabled/disabled icon repeated there

		sub->appendItem(T_("Enable"), [this, guid] { PluginUtils::enablePlugin(guid, this); }, IconManager::menuIcon(IDI_GREEN_BALL), !plugin.enabled || !enabled);
		sub->appendItem(T_("Disable after restart"), [this, guid] { PluginUtils::disablePlugin(guid, this); }, IconManager::menuIcon(IDI_RED_BALL), plugin.enabled);

		sub->appendSeparator();
		sub->appendItem(T_("Configure"), [this, guid] { PluginUtils::configPlugin(guid, this); }, nullptr, enabled);

		auto commandIt = pluginCommands.find(guid);
		if(enabled && commandIt != pluginCommands.end()) {
			sub->appendSeparator();

			for(auto& i: commandIt->second) {
				dwt::IconPtr icon;
				if(!i.second.second.empty()) {
					try { icon = new dwt::Icon(File::toNativePath(Text::fromT(i.second.second)), dwt::Point(16, 16)); }
					catch(const dwt::DWTException&) { }
				}
				sub->appendItem(i.first, i.second.first, icon);
			}
		}
	}
}

void MainWindow::notify(const tstring& title, const tstring& message, function<void ()> callback, const dwt::IconPtr& balloonIcon) {
	// While locked, a balloon says what happened but not what was said, and clicking it opens the
	// window it refers to only once the client is unlocked.
	notifier->addMessage(str(TF_("DC++ - %1%") % title), locked ? T_("Unlock DC++ to see it.") : message,
		[this, callback] { handleRestore(); if(callback) runUnlocked(callback); }, balloonIcon);
}

void MainWindow::setStaticWindowState(const string& id, bool open) {
	if(toolbar)
		toolbar->setButtonChecked(id, open);

	auto i = viewIndexes.find(id);
	if(i != viewIndexes.end())
		viewMenu->checkItem(i->second, open);
}

void MainWindow::TrayPM() {
	if(!tray_pm && notifier->isVisible() && !onForeground()) {
		notifier->setIcon(IconManager::load(IDI_TRAY_PM, 16));
		tray_pm = true;
	}
}

void MainWindow::handleTabsTitleChanged(const tstring& title) {
	tabsTitle = title;
	updateTitle();
}

void MainWindow::updateTitle() {
	const auto version = _T(VERSIONSTRING) _T(" ") + Text::toT(buildLabel);
	if(locked) {
		// The caption shows on the taskbar and in Alt+Tab; don't name the hub or user in view.
		setText(_T(APPNAME) _T(" ") + version + _T(" - ") + T_("Locked"));
	} else {
		setText(tabsTitle.empty() ? _T(FULL_APPNAME) _T(" ") + version : _T(APPNAME) _T(" ") + version + _T(" - [") + tabsTitle + _T("]"));
	}
}

static void multiConnect(const string& group, TabViewPtr parent) {
	for(auto& i: FavoriteManager::getInstance()->getFavoriteHubs(group))
		HubFrame::openWindow(parent, i->getServer());
}

void MainWindow::handleFavHubsDropDown(const dwt::ScreenCoordinate& pt) {
	auto menu = addChild(ControlSeeds::menu);

	typedef map<string, Menu*, noCaseStringLess> GroupMenus;
	GroupMenus groupMenus;

	for(auto& i: FavoriteManager::getInstance()->getFavHubGroups())
		groupMenus[i.first] = nullptr;

	for(auto& i: groupMenus) {
		i.second = menu->appendPopup(escapeMenu(Text::toT(i.first)));
		auto group = i.first;
		i.second->appendItem(T_("Connect to all hubs in this group"), [=] { multiConnect(group, getTabView()); });
		i.second->appendSeparator();
	}

	for(auto entry: FavoriteManager::getInstance()->getFavoriteHubs()) {
		auto groupMenu = groupMenus.find(entry->getGroup());
		((groupMenu == groupMenus.end()) ? menu.get() : groupMenu->second)->appendItem(
			escapeMenu(Text::toT(entry->getName())),
			[this, entry] { HubFrame::openWindow(getTabView(), entry->getServer()); });
	}

	menu->open(pt);
}

void addActiveParam(WindowParams& params) {
	params["Active"] = WindowParam("1");
}

template<typename T, typename configureF>
void addRecentMenu(Menu* menu, MainWindow* mainWindow, const tstring& text, unsigned iconId, unsigned favIconId, configureF f) {
	auto popup = menu->appendPopup(text, IconManager::menuIcon(iconId));
	popup->appendItem(T_("&Configure..."), std::bind(f, mainWindow, T::id, text),
		IconManager::menuIcon(IDI_SETTINGS), true, true);
	popup->appendSeparator();

	const auto& recent = WindowManager::getInstance()->getRecent();
	auto it = recent.find(T::id);
	if(it == recent.end()) {
		popup->appendItem(T_("(No recent item found)"), nullptr, nullptr, false);
	} else {

		dwt::IconPtr favIcon = IconManager::menuIcon(favIconId);

		const auto& list = it->second;
		for(auto& i: list) {
			auto params = i.getParams();

			auto title = params.find("Title");
			if(title == params.end() || title->second.empty())
				continue;

			addActiveParam(params);

			popup->appendItem(escapeMenu(Text::toT(title->second)),
				std::bind(&T::parseWindowParams, mainWindow->getTabView(), params),
				T::isFavorite(params) ? favIcon : nullptr);
		}
	}
}

void MainWindow::handleRecent(const dwt::ScreenCoordinate& pt) {
	auto menu = addChild(ControlSeeds::menu);

	auto f = &MainWindow::handleConfigureRecent;
	addRecentMenu<HubFrame>(menu.get(), this, T_("Recent hubs"), IDI_HUB, IDI_FAVORITE_HUBS, f);
	addRecentMenu<PrivateFrame>(menu.get(), this, T_("Recent PMs"), IDI_PRIVATE, IDI_FAVORITE_USER_ON, f);
	addRecentMenu<DirectoryListingFrame>(menu.get(), this, T_("Recent file lists"), IDI_DIRECTORY, IDI_FAVORITE_USER_ON, f);

	menu->open(pt);
}

void MainWindow::handleConfigureRecent(const string& id, const tstring& title) {
	ParamDlg dlg(this, title);
	dlg.addIntTextBox(T_("Maximum number of recent items to save"),
		Text::toT(std::to_string(WindowManager::getInstance()->getMaxRecentItems(id))), 0);
	if(dlg.run() == IDOK) {
		const unsigned max = Util::toUInt(Text::fromT(dlg.getValue()));
		dwt::MessageBox(this).show(str(TF_("%1% recent items will be saved from now on.") % max), title,
			dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONINFORMATION);
		WindowManager::getInstance()->setMaxRecentItems(id, max);
	}
}

void MainWindow::handlePlugins(const dwt::ScreenCoordinate& pt) {
	auto menu = addChild(ControlSeeds::menu);

	menu->setTitle(T_("Plugins"), IconManager::menuIcon(IDI_PLUGINS));
	addPluginCommands(menu.get());

	menu->open(pt);
}

void MainWindow::handlePluginSettings() {
	SettingsManager::getInstance()->set(SettingsManager::SETTINGS_PAGE, SettingsDialog::pluginPagePos);
	handleSettings();
}

void MainWindow::fillLimiterMenu(Menu* menu, bool upload) {
	const auto title = upload ? T_("Upload limit") : T_("Download limit");
	const auto menuIcon = IconManager::menuIcon(upload ? IDI_ULIMIT : IDI_DLIMIT);
	menu->setTitle(title, menuIcon);

	const auto setting = ThrottleManager::getCurSetting(
		upload ? SettingsManager::MAX_UPLOAD_SPEED_MAIN : SettingsManager::MAX_DOWNLOAD_SPEED_MAIN);
	const int64_t x = SettingsManager::getInstance()->get(setting);

	int64_t arr[] = { 0 /* disabled */, x /* current value */,
		x + 1, x + 2, x + 5, x + 10, x + 20, x + 50, x + 100,
		x - 1, x - 2, x - 5, x - 10, x - 20, x - 50, x - 100,
		x * 11 / 10, x * 6 / 5, x * 3 / 2, x * 2, x * 3, x * 4, x * 5, x * 10, x * 100,
		x * 10 / 11, x * 5 / 6, x * 2 / 3, x / 2, x / 3, x / 4, x / 5, x / 10, x / 100 };

	// set ensures ordered unique members; remove_if performs range and relevancy checking.
	auto minDelta = (x >= 1024) ? (20 * pow(1024, floor(log(static_cast<float>(x)) / log(1024.)) - 1)) : 0;
	set<int> values(std::begin(arr), std::remove_if(std::begin(arr), std::end(arr), [x, minDelta](int64_t i) {
		return i < 0 || i > ThrottleManager::MAX_LIMIT ||
			(minDelta && i != x && abs(i - x) < minDelta); // not too close to the original value
	}));

	for(auto value: values) {
		auto same = value == x;
		auto formatted = Text::toT(Util::formatBytes(TransferRate::fromKiB(value)));
		auto pos = menu->appendItem(value ? escapeMenu(str(TF_("%1%/s") % formatted)) : T_("Disabled"),
			[setting, value] { ThrottleManager::setSetting(setting, value); }, 0, !same);
		if(same)
			menu->checkItem(pos);
		if(!value)
			menu->appendSeparator();
	}

	menu->appendSeparator();
	menu->appendItem(T_("Custom..."), [this, title, setting, x] {
		ParamDlg dlg(this, title);
		dlg.addIntTextBox(T_("New limit (KiB/s) (0 = infinite)"), Text::toT(std::to_string(x)), 0, ThrottleManager::MAX_LIMIT);
		if(dlg.run() == IDOK) {
			ThrottleManager::setSetting(setting, Util::toInt(Text::fromT(dlg.getValue())));
		}
	});
}

void MainWindow::handleLimiterMenu(bool upload) {
	auto menu = addChild(ControlSeeds::menu);
	fillLimiterMenu(menu.get(), upload);
	menu->open();
}

void MainWindow::handleReconnect() {
	forwardHub(&HubFrame::reconnect);
}

void MainWindow::forwardHub(void (HubFrame::*f)()) {
	HubFrame* active = dynamic_cast<HubFrame*>(getTabView()->getActive());
	if(active) {
		(active->*f)();
	}
}

void MainWindow::handleTaskbarOverlay() {
	if(!SETTING(ENABLE_TASKBAR_PREVIEW)) { return; }
	tabs->setOverlayIcon(tabs->getActive(), IconManager::load(away ? IDI_RED_BALL : IDI_GREEN_BALL, 16), away ? _T("Away") : _T("Available"));
}

void MainWindow::handleQuickConnect() {
	if(!UiServices::checkNick())
		return;

	ParamDlg dlg(this, T_("Quick Connect"), T_("Hub address or Magnet link"));
	if(dlg.run() == IDOK && !LinkActions::parseLink(dlg.getValue(), false)) {
		HubFrame::openWindow(getTabView(), Text::fromT(dlg.getValue()));
	}
}

void MainWindow::handleConnectFavHubGroup() {
	if(!UiServices::checkNick())
		return;

	tstring group;
	if(chooseFavHubGroup(T_("Connect to a favorite hub group"), group)) {
		const auto& hubs = FavoriteManager::getInstance()->getFavoriteHubs(Text::fromT(group));
		for(auto& hub: hubs) {
			HubFrame::openWindow(getTabView(), hub->getServer());
		}
	}
}

void MainWindow::handleSized(const dwt::SizedEvent& sz) {
	if(sz.isMinimized) {
		handleMinimized();
	} else if(sz.isMaximized || sz.isRestored) {
		if(SETTING(AUTO_AWAY)) {
			Util::decAway();
		}
		if(!SETTING(ALWAYS_TRAY)) {
			notifier->setVisible(false);
		}
		layout();
	}
}

void MainWindow::handleMinimized() {
	lockOnMinimize();
	if(SETTING(AUTO_AWAY)) {
		Util::incAway();
	}
	if(SETTING(MINIMIZE_TRAY) != KeyState::isShift()) {
		if(!SETTING(ALWAYS_TRAY)) {
			notifier->setVisible(true);
		}
		setVisible(false);
	}
}

LRESULT MainWindow::handleActivateApp(WPARAM wParam) {
	if(wParam == TRUE && tray_pm) {
		notifier->setIcon(mainSmallIcon);
		tray_pm = false;
	}
	return 0;
}

void MainWindow::statusMessage(time_t t, const string& m) {
	if(!status)
		return;

	string message(m);
	ChatText::reducePaths(message);
	status->setText(STATUS_STATUS, Text::toT("[" + Util::getShortTimeString(t) + "] " + message));
}

bool MainWindow::chooseFavHubGroup(const tstring& title, tstring& group) {
	set<tstring, noCaseStringLess> groups;

	const FavHubGroups& favHubGroups = FavoriteManager::getInstance()->getFavHubGroups();
	if(favHubGroups.empty()) {
		dwt::MessageBox(this).show(T_("No favorite hub group found"), _T(APPNAME) _T(" ") _T(VERSIONSTRING),
			dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONEXCLAMATION);
		return false;
	}

	for(auto& i: favHubGroups)
		groups.insert(Text::toT(i.first));

	ParamDlg dlg(this, title, T_("Select a favorite hub group"), TStringList(groups.begin(), groups.end()));
	if(dlg.run() == IDOK) {
		group = dlg.getValue();
		return true;
	}
	return false;
}

void MainWindow::setSaveTimer() {
	setTimer([this]() -> bool { saveSettings(); return true; }, SETTING(SETTINGS_SAVE_INTERVAL) * 60 * 1000, TIMER_SAVE);
}

void MainWindow::saveSettings() {
	saveWindowSettings();
	SettingsManager::getInstance()->save();
}

void MainWindow::saveWindowSettings() {
	{
		const auto& views = tabs->getChildren();
		auto active = tabs->getActive();

		auto wm = WindowManager::getInstance();
		wm->clear();

		for(auto& i: views) {
			auto child = static_cast<MDIChildFrame<dwt::Container>*>(i);
			auto params = child->getWindowParams();
			if(child == active)
				addActiveParam(params);
			wm->add(child->getId(), params);
		}
	}

	SettingsManager::getInstance()->set(SettingsManager::TRANSFERS_PANED_POS, paned->getSplitterPos(0));

	WINDOWPLACEMENT wp { sizeof(wp) };
	if(::GetWindowPlacement(this->handle(), &wp)) {

		dwt::Rectangle rect { wp.rcNormalPosition };
		SettingsManager::getInstance()->set(SettingsManager::MAIN_WINDOW_POS_X, static_cast<int>(rect.left()));
		SettingsManager::getInstance()->set(SettingsManager::MAIN_WINDOW_POS_Y, static_cast<int>(rect.top()));
		SettingsManager::getInstance()->set(SettingsManager::MAIN_WINDOW_SIZE_X, static_cast<int>(rect.width()));
		SettingsManager::getInstance()->set(SettingsManager::MAIN_WINDOW_SIZE_Y, static_cast<int>(rect.height()));

		if(wp.showCmd == SW_SHOWNORMAL || wp.showCmd == SW_SHOW || wp.showCmd == SW_SHOWMAXIMIZED || wp.showCmd == SW_MAXIMIZE) {
			SettingsManager::getInstance()->set(SettingsManager::MAIN_WINDOW_STATE, static_cast<int>(wp.showCmd));
		}
	}
}

bool MainWindow::handleClosing() {
	if(!closing()) {
		if(confirmExit())
		{
			web::WebServerManager::getInstance()->setShutdownF(nullptr);
			// Nothing may touch hubs while the windows go away.
			web::WebServerManager::getInstance()->setCoreExecutor([](std::function<void ()>) { });
			web::SettingApi::setCoreSettingsChanged(nullptr);
			geoUpdater.stop();
			saveWindowSettings();

			setVisible(false);
			if(transfers)
				transfers->prepareClose();

			PrivateChatManager::getInstance()->removeListener(this);
			PrivateChatManager::getInstance()->setAcceptConnectionF(nullptr);
			HttpManager::getInstance()->removeListener(this);
			LogManager::getInstance()->removeListener(this);
			QueueManager::getInstance()->removeListener(this);

			SearchManager::getInstance()->disconnect();
			ConnectionManager::getInstance()->disconnect();

			DWORD id;
			dcdebug("Starting stopper\n");
			stopperThread = CreateThread(NULL, 0, &stopper, this, 0, &id);
		}
		return false;
	}

	dcdebug("Waiting for stopper\n");
	// This should end immediately, as it only should be the stopper that sends another WM_CLOSE
	WaitForSingleObject(stopperThread, 60*1000);
	CloseHandle(stopperThread);
	::PostQuitMessage(0);
	dcdebug("Quit message posted\n");

	UiServices::mainWindow = nullptr;
	return true;
}

void MainWindow::layout() {
	auto r = getContentRect();

	if(locked) {
		lockPanel->resize(r);
		return;
	}

	if(!rebar->empty()) {
		auto y = rebar->refresh();
		r.pos.y += y;
		r.size.y -= y;
	}

	if(status) {
		r.size.y -= status->refresh();
	}

	paned->resize(r);
}

LRESULT MainWindow::handleWhereAreYou() {
	return SingleInstance::WMU_WHERE_ARE_YOU;
}

void MainWindow::updatePrivateSend() {
	if(closing() || !DirectTransferManager::available())
		return;

	privateSendNotifications.update(DirectTransferManager::getInstance()->snapshot());
	if(SETTING(ENABLE_PRIVATE_SEND)) {
		for(const auto& row : privateSendNotifications.notices()) {
			const auto text = str(TF_("*** Private Send: %1% file \"%2%\" (%3%) - %4%. Open Private Send from the chat menu to view it.") %
				(row.incoming ? T_("Incoming") : T_("Outgoing")) % Text::toT(row.name) %
				Text::toT(Util::formatBytes(row.size)) % Text::toT(row.status));
			if(PrivateFrame::privateSendNotice(tabs, row.contact, text))
				privateSendNotifications.delivered(row.id);
		}
	}

	if(!status)
		return;

	const auto pending = privateSendNotifications.pending();
	privateSendBlink = !privateSendBlink;
	const auto visible = pending.empty() || !privateSendNotifications.needsAttention() || privateSendBlink;
	status->setIcon(STATUS_PRIVATE_SEND, visible ? IconManager::statusIcon(IDI_FILE) : nullptr);
	status->setText(STATUS_PRIVATE_SEND, pending.empty() ? Util::emptyStringT : Text::toT(std::to_string(pending.size())));
	status->setToolTip(STATUS_PRIVATE_SEND, pending.empty() ? T_("No pending private files") :
		str(TF_("%1% private file offer(s) - click to review") % pending.size()));
}

void MainWindow::handlePrivateSend() {
	if(closing() || privateSendOpen)
		return;

	updatePrivateSend();
	const auto pending = privateSendNotifications.pending();
	if(pending.size() == 1) {
		openPrivateSend(pending.front().contact, pending.front().id);
	} else if(!pending.empty()) {
		auto menu = addChild(ControlSeeds::menu);
		for(const auto& row : pending) {
			const auto peer = row.contact;
			const auto transfer = row.id;
			menu->appendItem(escapeMenu(UserPresentation::getNicks(peer.user->getCID()) + _T(": ") + Text::toT(row.name)),
				[this, peer, transfer] { openPrivateSend(peer, transfer); });
		}
		menu->open();
	}
}

void MainWindow::openPrivateSend(const HintedUser& peer, const string& transfer) {
	if(closing() || privateSendOpen || !DirectTransferManager::available())
		return;

	privateSendOpen = true;
	ScopedFunctor([this] { privateSendOpen = false; });
	privateSendNotifications.update(DirectTransferManager::getInstance()->snapshot());
	privateSendNotifications.acknowledge(peer);
	updatePrivateSend();
	PrivateSendDlg(this, peer, transfer).run();
	updatePrivateSend();
}

void MainWindow::updateStatus() {
	uint64_t now= GET_TICK();
	uint64_t tdiff = now - lastTick;
	if (tdiff < 100) {
		tdiff = 1;
	}

	uint64_t up = Socket::getTotalUp();
	uint64_t down = Socket::getTotalDown();
	uint64_t updiff = up - lastUp;
	uint64_t downdiff = down - lastDown;

	lastTick = now;
	lastUp = up;
	lastDown = down;

	/** @todo move this to client/ */
	SettingsManager::getInstance()->set(SettingsManager::TOTAL_UPLOAD, SETTING(TOTAL_UPLOAD) + static_cast<int64_t>(updiff));
	SettingsManager::getInstance()->set(SettingsManager::TOTAL_DOWNLOAD, SETTING(TOTAL_DOWNLOAD) + static_cast<int64_t>(downdiff));

	if(SETTING(AWAY_IDLE)) {
		LASTINPUTINFO info = { sizeof(LASTINPUTINFO) };
		// Somebody using the web interface counts as being at the computer.
		const auto webServer = web::WebServerManager::getInstance();
		const auto webIdle = webServer ? webServer->getUserIdleMillis() : (std::numeric_limits<uint64_t>::max)();
		if((::GetLastInputInfo(&info) && static_cast<int64_t>(::GetTickCount() - info.dwTime) > SETTING(AWAY_IDLE) * 60 * 1000 &&
			webIdle > static_cast<uint64_t>(SETTING(AWAY_IDLE)) * 60 * 1000) ^ awayIdle)
		{
			awayIdle = !awayIdle;
			Util::setIdleAway(awayIdle);
		}
	}

	if(!status)
		return;

	if(Util::getAway() != away) {
		away = !away;
		updateAwayStatus();
	}

	tstring s = Text::toT(Client::getCounts());
	status->setText(STATUS_COUNTS, s);
	status->setToolTip(STATUS_COUNTS, str(TF_("Hubs: %1%") % s));

	auto freeSlots = UploadManager::getInstance()->getFreeSlots();
	auto totalSlots = SETTING(SLOTS);
	status->setText(STATUS_SLOTS, str(TF_("%1%/%2%") % freeSlots % totalSlots), true);
	status->setToolTip(STATUS_SLOTS, str(TF_("%1% free slots of %2% total upload slots - Click to adjust") % freeSlots % totalSlots));
	if(!freeSlots ^ fullSlots) {
		fullSlots = !freeSlots;
		status->setIcon(STATUS_SLOTS, IconManager::statusIcon(fullSlots ? IDI_SLOTS_FULL : IDI_SLOTS));
	}

	if (!lastGetShare || now > lastGetShare + (60 * 1000)) {
		lastGetShare = now;
		s = Text::toT(Util::formatBytes(ShareManager::getInstance()->getShareSize()));
		status->setText(STATUS_SHARE_SIZE, s);
		status->setToolTip(STATUS_SHARE_SIZE, str(TF_("Share size: %1%") % s));
	}

	s = Text::toT(std::to_string(ShareManager::getInstance()->getSharedFiles()));
	status->setText(STATUS_FILES_SHARED, s);
	status->setToolTip(STATUS_FILES_SHARED, str(TF_("Files shared: %1%") % s));

	s = Text::toT(Util::formatBytes(down));
	status->setText(STATUS_DOWN_TOTAL, s);
	status->setToolTip(STATUS_DOWN_TOTAL, str(TF_("D: %1%") % s));

	s = Text::toT(Util::formatBytes(up));
	status->setText(STATUS_UP_TOTAL, s);
	status->setToolTip(STATUS_UP_TOTAL, str(TF_("U: %1%") % s));

	s = Text::toT(Util::formatBytes((downdiff*1000)/tdiff));
	status->setText(STATUS_DOWN_DIFF, str(TF_("%1%/s") % s));
	status->setToolTip(STATUS_DOWN_DIFF, str(TF_("D: %1%/s (%2%)") % s % DownloadManager::getInstance()->getDownloadCount()));

	s = Text::toT(Util::formatBytes((updiff*1000)/tdiff));
	status->setText(STATUS_UP_DIFF, str(TF_("%1%/s") % s));
	status->setToolTip(STATUS_UP_DIFF, str(TF_("U: %1%/s (%2%)") % s % UploadManager::getInstance()->getUploadCount()));

	s = Text::toT(Util::formatBytes(ThrottleManager::getDownLimitBytes()));
	status->setText(STATUS_DOWN_LIMIT, str(TF_("%1%/s") % s));
	status->setToolTip(STATUS_DOWN_LIMIT, str(TF_("Download limit: %1%/s - Click to adjust") % s));

	s = Text::toT(Util::formatBytes(ThrottleManager::getUpLimitBytes()));
	status->setText(STATUS_UP_LIMIT, str(TF_("%1%/s") % s));
	status->setToolTip(STATUS_UP_LIMIT, str(TF_("Upload limit: %1%/s - Click to adjust") % s));
}

void MainWindow::updateAwayStatus() {
	status->setIcon(STATUS_AWAY, IconManager::statusIcon(away ? IDI_USER_AWAY : IDI_USER));
	status->setToolTip(STATUS_AWAY, away ? (T_("Status: Away - Double-click to switch to Available")) :
		(T_("Status: Available - Double-click to switch to Away")));

	handleTaskbarOverlay();
}

MainWindow::~MainWindow() {
	dwt::Application::instance().removeFilter(filterIter);
	dwt::Application::instance().removeKeyboardFilter(keyboardFilterIter);
}

void MainWindow::openSettings(const std::type_info& page) {
	settingsPage = &page;
	handleSettings();
}

void MainWindow::handleSettings() {
	// this may be called directly from the tray icon when the main window is still hidden
	if(isIconic())
		handleRestore();

	auto prevTCP = SETTING(TCP_PORT);
	auto prevUDP = SETTING(UDP_PORT);
	auto prevTLS = SETTING(TLS_PORT);

	auto prevConn = SETTING(INCOMING_CONNECTIONS);
	auto prevConn6 = SETTING(INCOMING_CONNECTIONS6);
	auto prevMapper = SETTING(MAPPER);
	auto prevMapper6 = SETTING(MAPPER6);
	auto prevIsBroad = SETTING(BROAD_DETECTION);
	auto prevIsBroad6 = SETTING(BROAD_DETECTION6);
	auto prevBind = SETTING(BIND_ADDRESS);
	auto prevBind6 = SETTING(BIND_ADDRESS6);
	auto prevProxy = CONNSETTING(OUTGOING_CONNECTIONS);

	auto prevGeo = SETTING(GET_USER_COUNTRY);
	auto prevGeoFormat = SETTING(COUNTRY_FORMAT);
	auto prevGeoAccount = SETTING(MAXMIND_ACCOUNT_ID);
	auto prevGeoSource = SETTING(GEOIP_DOWNLOAD_URL);
	auto prevGeoTesting = SETTING(GEOIP_USE_MAXMIND);
	auto prevGeoKey = SETTING(MAXMIND_LICENSE_KEY);

	auto prevFont = SETTING(MAIN_FONT);
	auto prevUploadFont = SETTING(UPLOAD_FONT);
	auto prevDownloadFont = SETTING(DOWNLOAD_FONT);

	auto prevTray = SETTING(ALWAYS_TRAY);
	auto prevSortFavUsersFirst = SETTING(SORT_FAVUSERS_FIRST);
	auto prevURLReg = SETTING(URL_HANDLER);
	auto prevMagnetReg = SETTING(MAGNET_REGISTER);
	auto prevDcextReg = SETTING(DCEXT_REGISTER);
	auto prevSystemStartupReg = SETTING(REGISTER_SYSTEM_STARTUP);
	auto prevSettingsSave = SETTING(SETTINGS_SAVE_INTERVAL);

	SettingsDialog dialog(this);
	if(settingsPage) {
		dialog.setInitialPage(*settingsPage);
		settingsPage = nullptr;
	}
	if(dialog.run() == IDOK) {
		SettingsManager::getInstance()->save();

		try {
			ConnectivityManager::getInstance()->setup((SETTING(INCOMING_CONNECTIONS) != prevConn ||
				SETTING(TCP_PORT) != prevTCP || SETTING(UDP_PORT) != prevUDP || SETTING(TLS_PORT) != prevTLS ||
				SETTING(MAPPER) != prevMapper || prevIsBroad != SETTING(BROAD_DETECTION) ||
				SETTING(BIND_ADDRESS) != prevBind), 
				(SETTING(INCOMING_CONNECTIONS6) != prevConn6 || 
				SETTING(TCP_PORT) != prevTCP || SETTING(UDP_PORT) != prevUDP || SETTING(TLS_PORT) != prevTLS ||
				SETTING(MAPPER6) != prevMapper6 || prevIsBroad6 != SETTING(BROAD_DETECTION6) ||
				SETTING(BIND_ADDRESS6) != prevBind6));
		} catch (const Exception& e) {
			showPortsError(e.getError());
		}

		auto outConns = CONNSETTING(OUTGOING_CONNECTIONS);
		if(outConns != prevProxy || outConns == SettingsManager::OUTGOING_SOCKS5) {
			Socket::socksUpdated();
		}

		ClientManager::getInstance()->infoUpdated();
		HubFrame::refreshUserIconSizes();

		if(SETTING(GET_USER_COUNTRY) != prevGeo) {
			if(SETTING(GET_USER_COUNTRY))
				GeoManager::getInstance()->init();
			else {
				geoUpdater.stop();
				GeoManager::getInstance()->close();
			}
		}
		if(SETTING(MAXMIND_ACCOUNT_ID) != prevGeoAccount || SETTING(MAXMIND_LICENSE_KEY) != prevGeoKey ||
			SETTING(GEOIP_DOWNLOAD_URL) != prevGeoSource || SETTING(GEOIP_USE_MAXMIND) != prevGeoTesting) {
			geoUpdater.stop();
			geoUpdater.startUpdate(true);
		} else {
			checkGeoUpdate();
		}

		if(prevGeo != SETTING(GET_USER_COUNTRY) || prevGeoFormat != SETTING(COUNTRY_FORMAT))
			refreshGeo();

		refreshAppearance(prevFont, prevUploadFont, prevDownloadFont);

		if(SETTING(ALWAYS_TRAY) != prevTray)
			notifier->setVisible(SETTING(ALWAYS_TRAY));

		if(SETTING(SORT_FAVUSERS_FIRST) != prevSortFavUsersFirst)
			HubFrame::resortUsers();

		if(SETTING(URL_HANDLER) != prevURLReg)
			ShellIntegration::registerHubHandlers();
		if(SETTING(MAGNET_REGISTER) != prevMagnetReg)
			ShellIntegration::registerMagnetHandler();
		if(SETTING(DCEXT_REGISTER) != prevDcextReg)
			ShellIntegration::registerDcextHandler();
		
		if(SETTING(REGISTER_SYSTEM_STARTUP) != prevSystemStartupReg)
			ShellIntegration::setApplicationStartup();

		if(SETTING(SETTINGS_SAVE_INTERVAL) != prevSettingsSave)
			setSaveTimer();

		refreshPluginMenu();
		ExperimentalFrame::settingsChanged();
	}
	if(dialog.experimentalWindowRequested()) {
		ExperimentalFrame::openPage(getTabView(), static_cast<ExperimentalFrame::Page>(dialog.experimentalPage()));
	}
	// Commit the live width preview on OK, or restore the saved width on Cancel.
	// Style changes still take effect at startup; use the running strip's style.
	const auto tabWidth = std::clamp(SETTING(TAB_WIDTH), 100, 1000);
	tabs->setWidthConfig(tabs->hasStyle(TCS_OWNERDRAWFIXED) ? tabWidth : (tabWidth - 100) / 9);
	reloadThemes();
}

void MainWindow::themeChanged(const string& previousFont, const string& previousUploadFont, const string& previousDownloadFont) {
	refreshAppearance(previousFont, previousUploadFont, previousDownloadFont);
	reloadThemes();
}

void MainWindow::geoSettingsChanged() {
	geoUpdater.stop();
	geoUpdater.startUpdate(true);
}

void MainWindow::refreshAppearance(const string& previousFont, const string& previousUploadFont, const string& previousDownloadFont) {
	dwt::Appearance::UpdateScope update(dwt::Application::instance().getAppearance());
	if(SETTING(MAIN_FONT) != previousFont) {
		UiServices::initFont();
	}
	if(SETTING(UPLOAD_FONT) != previousUploadFont) UiFonts::updateUploadFont();
	if(SETTING(DOWNLOAD_FONT) != previousDownloadFont) UiFonts::updateDownloadFont();
	HubFrame::refreshRichTextSettings();
	PrivateFrame::refreshRichTextSettings();
	AppAppearance::refreshTheme();
	if(themeSelector) {
		// A theme can change the main font; keep the band at the new control height.
		themeBand->row(0).size = themeSelector->getPreferredSize().y;
		themeBand->setSpacing(themeBand->scale(3));
		const auto preferred = themeBand->getPreferredSize();
		for(unsigned i = 0; i < rebar->size(); ++i) {
			REBARBANDINFO info = { sizeof(info), RBBIM_CHILD | RBBIM_CHILDSIZE };
			rebar->sendMessage(RB_GETBANDINFO, i, reinterpret_cast<LPARAM>(&info));
			if(info.hwndChild != themeBand->handle()) continue;
			info.fMask |= RBBIM_SIZE;
			info.cx = preferred.x;
			info.cxMinChild = preferred.x;
			info.cyMinChild = preferred.y;
			rebar->sendMessage(RB_SETBANDINFO, i, reinterpret_cast<LPARAM>(&info));
			break;
		}
		themeBand->layout();
	}
	layout();
	// Font changes can expose space formerly occupied by the taller combo.
	// Queue one complete band repaint after all native child layout is finished.
	::RedrawWindow(rebar->handle(), nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void MainWindow::showPortsError(const string& port) {
	dwt::MessageBox(this).show(Text::toT(str(F_(
		"Unable to open %1% port. Searching or file transfers will not work correctly until you "
		"change settings or turn off any application that might be using that port."
		) % port)), _T(APPNAME) _T(" ") _T(VERSIONSTRING), dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONSTOP);
}

void MainWindow::handleOpenFileList() {
	tstring file;
	if(FilePickers::browseFileList(this, file)) {
		auto u = DirectoryListing::getUserFromFilename(Text::fromT(file));
		if(u) {
			DirectoryListingFrame::openWindow(getTabView(), file, Util::emptyStringT,
				HintedUser(u, Util::emptyString), 0, DirectoryListingFrame::FORCE_ACTIVE);
		} else {
			dwt::MessageBox(this).show(T_("Invalid file list name"), _T(APPNAME) _T(" ") _T(VERSIONSTRING),
				dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONEXCLAMATION);
		}
	}
}

DWORD WINAPI MainWindow::stopper(void* p) {
	MainWindow* mf = reinterpret_cast<MainWindow*>(p);
	HWND wnd, wnd2 = NULL;

	while( (wnd=::GetWindow(mf->getTabView()->handle(), GW_CHILD)) != NULL) {
		if(wnd == wnd2) {
			::Sleep(100);
		} else {
			::PostMessage(wnd, WM_CLOSE, 0, 0);
			wnd2 = wnd;
		}
	}

	::PostMessage(mf->handle(), WM_CLOSE, 0, 0);
	return 0;
}

class ListMatcher : public Thread {
public:
	ListMatcher(StringList&& files) : files(move(files)) { }

	int run() {
		for(auto& i: files) {
			UserPtr u = DirectoryListing::getUserFromFilename(i);
			if (!u)
				continue;
			HintedUser user(u, Util::emptyString);
			DirectoryListing dl(user);
			try {
				dl.loadFile(i);
				int matched = QueueManager::getInstance()->matchListing(dl);
				LogManager::getInstance()->message(str(FN_("%1%: matched %2% file", "%1%: matched %2% files", matched)
				% Text::toDisplayName(Util::toString(ClientManager::getInstance()->getNicks(user)))
				% matched), LogMessage::SEV_INFO, _("Queue"));
			} catch(const Exception&) {
			}
		}
		delete this;
		return 0;
	}

private:
	StringList files;
};

void MainWindow::handleMatchAll() {
	auto matcher = new ListMatcher(File::findFiles(Util::getListPath(), "*.xml*"));
	try {
		matcher->start();
	} catch(const ThreadException& e) {
		LogManager::getInstance()->message(e.getError(), LogMessage::SEV_ERROR, _("Application"));
		delete matcher;
	}
}

void MainWindow::handleActivate(bool active) {
	if(locked) {
		if(active) {
			lockPassword->setFocus();
		}
		return;
	}

	// hide the temporary menu bar when moving out of the main window
	if(!active && !SETTING(SHOW_MENU_BAR) && ::GetMenu(handle())) {
		setMenuBar(nullptr);
	}

	// focus the active tab window
	Container* w = getTabView()->getActive();
	if(w) {
		w->setFocus();
	}
}

void MainWindow::completeVersionUpdate(bool success, const string& result) {
	if(success) { try {
		SimpleXML xml;
		xml.fromXML(result);
		xml.stepIn();

		string url = Text::fromT(links.homepage);

		if(xml.findChild("Version")) {
			auto remoteVersion = Util::toDouble(xml.getChildData());
			auto newStable = remoteVersion > VERSIONFLOAT;

			bool newTesting = false;
			if ((SETTING(TESTING_STATUS) != SettingsManager::TESTING_DISABLED) && !newStable && (GET_TIME() % (60 * 60) < 5 * 60)) {
				// when available, we offer a testing release to a random subset of users; 
				// for those who is using the latest stable version and did not opt-out of displaying testing related info
				// plus has some luck so the current time is in the first 5 minutes of the current hour.
				xml.resetCurrentChild();
				if(xml.findChild("TestingVersion")) {
					auto remoteTestingVersion = Util::toDouble(xml.getChildData());
					newTesting = remoteTestingVersion > VERSIONFLOAT;
				}
			}

			if(newStable || newTesting) {
				xml.resetCurrentChild();
				if(xml.findChild(newTesting ? "TestingURL" : "URL")) {
					url = xml.getChildData();
				}
				xml.resetCurrentChild();
				if(xml.findChild(newTesting ? "TestingTitle" : "Title")) {
					const string& title = xml.getChildData();
					xml.resetCurrentChild();
					if(xml.findChild(newTesting ? "TestingMessage" : "Message")) {
						if(url.empty()) {
							const string& msg = xml.getChildData();
							dwt::MessageBox(this).show(Text::toT(msg), Text::toT(title));
						} else {
							if(dwt::MessageBox(this).show(
								str(TF_("%1%\nOpen download page?") % Text::toT(xml.getChildData())), Text::toT(title),
								dwt::MessageBox::BOX_YESNO, dwt::MessageBox::BOX_ICONQUESTION) == IDYES)
							{
								ShellActions::openLink(Text::toT(url));
							}
						}
					}
				}

			} else if(remoteVersion < VERSIONFLOAT) {
				// how awesome, the user is using a testing version!

				if(SETTING(TESTING_STATUS) == SettingsManager::TESTING_ENABLED) {
					notify(T_("Testing version of DC++"),
						T_("Thank you for using a testing version of DC++!") + _T("\n\n") +
						T_("Feel free to report any bug via Help > Links > Report a bug.") + _T("\n\n") +
						T_("This message will show up in the status bar in the future.") + _T("\n") +
						T_("Testing nags can be fully disabled via Settings > Advanced."),
					nullptr, nullptr),
					SettingsManager::getInstance()->set(SettingsManager::TESTING_STATUS,
						SettingsManager::TESTING_SEEN_ONCE);

				} else if(SETTING(TESTING_STATUS) == SettingsManager::TESTING_SEEN_ONCE) {
					if(status) {
						status->setText(STATUS_STATUS,
							T_("Thank you for using a testing version of DC++!") + _T(" ") +
							T_("Feel free to report any bug via Help > Links > Report a bug."));
					}
				}
			}
		}

		xml.resetCurrentChild();
		if(xml.findChild("Links")) {
			xml.stepIn();
			if(xml.findChild("Community")) {
				links.community = Text::toT(xml.getChildData());
			}
			xml.stepOut();
		}

		xml.resetCurrentChild();
		if(xml.findChild("Blacklist")) {
			xml.stepIn();
			while(xml.findChild("Blacklisted")) {
				const string& domain = xml.getChildAttrib("Domain");
				if(domain.empty())
					continue;
				const string& reason = xml.getChildAttrib("Reason");
				if(reason.empty())
					continue;
				FavoriteManager::getInstance()->addBlacklist(domain, reason);
			}
			xml.stepOut();
		}

		xml.stepOut();
	} catch (const Exception&) { } }

	// Start local database updates after startup.
	if(SETTING(GET_USER_COUNTRY)) {
		checkGeoUpdate();
	}
}

void MainWindow::checkGeoUpdate() {
	if(!stopperThread)
		geoUpdater.startUpdate(false);
}

void MainWindow::updateGeo() {
	if(SETTING(GET_USER_COUNTRY))
		geoUpdater.startUpdate(true);
	else
		dwt::MessageBox(this).show(T_("IP -> country mappings are disabled. Turn them back on via Settings > Appearance."), _T(APPNAME),
			dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONEXCLAMATION);
}

void MainWindow::parseCommandLine(const tstring& cmdLine) {
	// this string may or may not contain the executable's path at the beginning.

	tstring::size_type i;

	if( (i = cmdLine.find(_T("dchub://"))) != tstring::npos ||
		(i = cmdLine.find(_T("nmdcs://"))) != tstring::npos ||
		(i = cmdLine.find(_T("adc://"))) != tstring::npos ||
		(i = cmdLine.find(_T("adcs://"))) != tstring::npos ||
		(i = cmdLine.find(_T("magnet:?"))) != tstring::npos )
	{
		LinkActions::parseLink(cmdLine.substr(i), false);

	} else if((i = cmdLine.find(_T("dcext:"))) != tstring::npos) {
		auto path = Text::fromT(cmdLine.substr(i + 6));
		Util::sanitizeUrl(path);
		PluginInfoDlg(this, path).run();
	}
}

LRESULT MainWindow::handleCopyData(LPARAM lParam) {
	// Links and magnets passed on by another instance open once the client is unlocked.
	tstring line = reinterpret_cast<LPCTSTR>(reinterpret_cast<COPYDATASTRUCT*>(lParam)->lpData);
	runUnlocked([this, line] { parseCommandLine(line); });
	return TRUE;
}

void MainWindow::handleHashProgress() {
	HashProgressDlg(this, false).run();
}

void MainWindow::handleCloseFavGroup(bool reversed) {
	tstring group;
	if(chooseFavHubGroup(reversed ? T_("Close hubs not in a favorite group") : T_("Close all hubs of a favorite group"), group))
		HubFrame::closeFavGroup(Text::fromT(group), reversed);
}

void MainWindow::handleAbout() {
	AboutDlg(this).run();
}

void MainWindow::handleOpenDownloadsDir() {
	auto directory = SETTING(DOWNLOAD_DIRECTORY);
	if(directory.empty())
		return;

	// ensureDirectory expects a path containing a trailing separator in order
	// to create the final directory component.
	if(directory.back() != '/' && directory.back() != '\\')
		directory += PATH_SEPARATOR;

	File::ensureDirectory(directory);
	ShellActions::openFile(Text::toT(directory));
}

LRESULT MainWindow::handleEndSession() {
	saveSettings();

	ConnectionManager::getInstance()->disconnectAll();

	// Poll to see if all queue items are stopped so their progress can be saved.
	// We've got at least 30 seconds here before termination but
	// also let's allow some time to get larger queues saved properly...
	// See https://learn.microsoft.com/en-us/previous-versions/windows/desktop/ms700677(v=vs.85)
	// Looks like these all still apply to Windows 10 / 11.

	for(int i = 0; (i < 20) && QueueManager::getInstance()->hasRunning(); i++) {
		::Sleep(200);
	}

	QueueManager::getInstance()->saveQueue();

	return 0;
}

void MainWindow::handleToolbarCustomized() {
	string setting;
	StringList list = toolbar->getLayout();
	for(auto i = list.begin(), iend = list.end(); i != iend; ++i) {
		setting += *i;
		if(i != iend - 1)
			setting += ',';
	}
	SettingsManager::getInstance()->set(SettingsManager::TOOLBAR, setting);
}

bool MainWindow::handleToolbarContextMenu(const dwt::ScreenCoordinate& pt) {
	auto menu = addChild(ControlSeeds::menu);
	menu->setTitle(T_("Toolbar"));

	menu->appendItem(T_("&Customize\tDouble-click"), [this] { toolbar->customize(); },
		IconManager::menuIcon(IDI_SETTINGS), true, true);

	{
		auto size = menu->appendPopup(T_("Size"));
		int sizes[] = { 16, 20, 22, 24, 32 };
		int setting = SETTING(TOOLBAR_SIZE);
		for(size_t i = 0, iend = sizeof(sizes) / sizeof(int); i < iend; ++i) {
			int n = sizes[i];
			unsigned pos = size->appendItem(Text::toT(std::to_string(n)), [=] { handleToolbarSize(n); });
			if(n == setting)
				size->checkItem(pos);
		}
	}

	menu->appendSeparator();
	menu->appendItem(T_("&Hide\tCtrl+1"), [this] { switchToolbar(); });

	menu->open(pt);
	return true;
}

void MainWindow::handleToolbarSize(int size) {
	SettingsManager::getInstance()->set(SettingsManager::TOOLBAR_SIZE, size);
	switchToolbar();
	switchToolbar();
}

void MainWindow::switchMenuBar() {
	auto show = !SETTING(SHOW_MENU_BAR);
	SettingsManager::getInstance()->set(SettingsManager::SHOW_MENU_BAR, show);
	setMenuBar(show ? mainMenu->handle() : nullptr);
	viewMenu->checkItem(viewIndexes["Menu"], show);

	if(!show) {
		dwt::MessageBox(this).show(T_("The menu bar is now hidden. Press Alt or F10 to temporarily bring it back into view."),
			_T(APPNAME) _T(" ") _T(VERSIONSTRING), dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONINFORMATION);
	}
}

void MainWindow::switchToolbar() {
	if(toolbar) {
		rebar->remove(themeBand);
		themeBand->close();
		themeBand = nullptr;
		themeSelector = nullptr;
		themePresets.clear();
		rebar->remove(toolbar);
		toolbar->close();
		toolbar = 0;

		SettingsManager::getInstance()->set(SettingsManager::SHOW_TOOLBAR, false);
		viewMenu->checkItem(viewIndexes["Toolbar"], false);

	} else {
		SettingsManager::getInstance()->set(SettingsManager::SHOW_TOOLBAR, true);
		initToolbar();

		// re-check currently opened static windows
		const auto& views = tabs->getChildren();
		for(auto& i: views) {
			toolbar->setButtonChecked(static_cast<MDIChildFrame<dwt::Container>*>(i)->getId(), true);
		}
	}

	layout();
}

void MainWindow::switchTransfers() {
	if(transfers) {
		transfers->prepareClose();
		paned->removeChild(transfers);
		transfers = 0;

		SettingsManager::getInstance()->set(SettingsManager::SHOW_TRANSFERVIEW, false);
		viewMenu->checkItem(viewIndexes["Transfers"], false);
	} else {
		SettingsManager::getInstance()->set(SettingsManager::SHOW_TRANSFERVIEW, true);
		initTransfers();
	}

	paned->layout();
}

void MainWindow::switchStatus() {
	if(status) {
		status->close();
		status = 0;

		SettingsManager::getInstance()->set(SettingsManager::SHOW_STATUSBAR, false);
		viewMenu->checkItem(viewIndexes["Status"], false);

	} else {
		SettingsManager::getInstance()->set(SettingsManager::SHOW_STATUSBAR, true);
		initStatusBar();
	}

	layout();
}

void MainWindow::handleSlotsMenu() {
	auto changeSlots = [this](int slots) -> function<void ()> { return [=] {
		SettingsManager::getInstance()->set(SettingsManager::SLOTS, slots);
		ThrottleManager::setSetting(ThrottleManager::getCurSetting(SettingsManager::SLOTS), slots);
		updateStatus();
	}; };

	auto menu = addChild(ControlSeeds::menu);

	menu->setTitle(T_("Upload slots"), IconManager::menuIcon(IDI_SLOTS));

	auto setting = SETTING(SLOTS);
	for(decltype(setting) i = 1; i < setting + 10; ++i) {
		auto pos = menu->appendItem(Text::toT(std::to_string(i)), changeSlots(i), nullptr, true, i == setting);
		if(i == setting)
			menu->checkItem(pos);
	}

	menu->open();
}

void MainWindow::handleRefreshFileList() {
	ShareManager::getInstance()->setDirty();
	ShareManager::getInstance()->refresh(true);
}

void MainWindow::handleRestore() {
	::SetForegroundWindow(handle());
	if(isIconic())
		restore();
	else
		setVisible(true);
}

namespace {
template<typename T> void wipe(std::basic_string<T>& text) {
	if(!text.empty()) {
		::SecureZeroMemory(&text[0], text.size() * sizeof(T));
	}
	text.clear();
}
}

bool MainWindow::hasLockPassword() {
	return PasswordHash::isValid(SETTING(LOCK_PASSWORD));
}

bool MainWindow::checkLockPassword(const tstring& password) {
	auto utf8 = Text::fromT(password);
	const bool match = PasswordHash::verify(utf8, SETTING(LOCK_PASSWORD));
	wipe(utf8);
	return match;
}

void MainWindow::initLockPanel() {
	// One centered column: a title, a hint, the password box, the Unlock button and a line for errors.
	lockPanel = addChild(Grid::Seed(1, 1));
	lockPanel->column(0).mode = GridInfo::FILL;
	lockPanel->column(0).align = GridInfo::CENTER;
	lockPanel->row(0).mode = GridInfo::FILL;
	lockPanel->row(0).align = GridInfo::CENTER;

	auto column = lockPanel->addChild(Grid::Seed(5, 1));
	column->setSpacing(column->scale(8));
	column->column(0) = GridInfo(column->scale(300), GridInfo::STATIC, GridInfo::STRETCH);

	Label::Seed centered;
	centered.style |= SS_CENTER;
	centered.caption = T_("DC++ is locked");
	lockTitle = column->addChild(centered);
	centered.caption = T_("Enter the lock password to use DC++ again.");
	lockHint = column->addChild(centered);

	lockPassword = column->addChild(ControlSeeds::Dialog::textBox);
	lockPassword->setPassword();

	lockButton = column->addChild(Button::Seed(T_("&Unlock")));
	lockButton->onClicked([this] { tryUnlock(); });

	centered.caption = Util::emptyStringT;
	lockError = column->addChild(centered);

	lockPanel->setVisible(false);
}

void MainWindow::refreshLockFonts() {
	// Follow the current theme's font; it may have changed since the last lock.
	auto lf = UiFonts::font->getLogFont();
	lf.lfHeight = lf.lfHeight * 8 / 5;
	lf.lfWeight = FW_BOLD;
	lockTitleFont = new dwt::Font(lf);
	lockTitle->setFont(lockTitleFont);
	lockHint->setFont(UiFonts::font);
	lockPassword->setFont(UiFonts::font);
	lockButton->setFont(UiFonts::font);
	lockError->setFont(UiFonts::font);
}

bool MainWindow::lock() {
	if(locked) {
		return true;
	}
	if(closing() || !hasLockPassword()) {
		return false;
	}
	if(!getEnabled()) {
		// A modal dialog is open and has the keyboard; lock as soon as it closes.
		lockPending = true;
		return true;
	}
	lockPending = false;

	if(!lockPanel) {
		initLockPanel();
	}
	refreshLockFonts();

	locked = true;
	// The controls' own flags: getVisible would also be false while the window itself is hidden,
	// as it is when DC++ starts locked or sits in the tray.
	lockedRebar = rebar->hasStyle(WS_VISIBLE);
	lockedStatus = status && status->hasStyle(WS_VISIBLE);
	setMenuBar(nullptr);
	rebar->setVisible(false);
	paned->setVisible(false);
	if(status) {
		status->setVisible(false);
	}

	// Taskbar previews would show each tab's name and contents; show the window's icon instead.
	tabs->setTabsHidden(true);
	BOOL on = TRUE;
	dwt::util::win32::dwm::setWindowAttribute(handle(), DWMWA_FORCE_ICONIC_REPRESENTATION, &on, sizeof(on));
	dwt::util::win32::dwm::setWindowAttribute(handle(), DWMWA_DISALLOW_PEEK, &on, sizeof(on));
	updateTitle();

	lockPassword->setText(Util::emptyStringT);
	lockError->setText(Util::emptyStringT);
	lockPanel->setVisible(true);
	layout();
	lockPanel->layout();
	// Taking the focus would activate a window that is hidden or in the background; handleActivate
	// focuses the password box when the window is next activated.
	if(::GetActiveWindow() == handle()) {
		lockPassword->setFocus();
	}

	// Paint the panel now: when a minimize follows, Windows takes its snapshot from what is drawn.
	redrawWindow(RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
	return true;
}

void MainWindow::lockOnMinimize() {
	if(SETTING(LOCK_ON_MINIMIZE)) {
		lock();
	}
}

void MainWindow::tryUnlock() {
	if(!locked) {
		return;
	}

	auto password = lockPassword->getText();
	lockPassword->setText(Util::emptyStringT);
	const bool match = !password.empty() && checkLockPassword(password);
	wipe(password);

	if(!match) {
		lockError->setText(T_("Wrong password. Try again."));
		lockPanel->layout();
		lockPassword->setFocus();
		return;
	}

	unlock();
}

void MainWindow::unlock() {
	if(!locked) {
		return;
	}
	locked = false;

	lockPanel->setVisible(false);
	lockError->setText(Util::emptyStringT);

	if(SETTING(SHOW_MENU_BAR)) {
		setMenuBar(mainMenu->handle());
	}
	if(lockedRebar) {
		rebar->setVisible(true);
	}
	paned->setVisible(true);
	if(status && lockedStatus) {
		status->setVisible(true);
	}

	BOOL off = FALSE;
	dwt::util::win32::dwm::setWindowAttribute(handle(), DWMWA_FORCE_ICONIC_REPRESENTATION, &off, sizeof(off));
	dwt::util::win32::dwm::setWindowAttribute(handle(), DWMWA_DISALLOW_PEEK, &off, sizeof(off));
	tabs->setTabsHidden(false);
	updateTitle();

	layout();
	handleActivate(true);
	redrawWindow(RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);

	// Balloon clicks and links that arrived while locked.
	auto actions = std::move(afterUnlock);
	afterUnlock.clear();
	for(auto& action: actions) {
		callAsync(action);
	}
}

void MainWindow::runUnlocked(function<void ()> f) {
	if(!locked) {
		f();
		return;
	}
	// Keep the most recent ones; a long lock shouldn't open dozens of windows at once.
	static const size_t maxHeld = 16;
	if(afterUnlock.size() >= maxHeld) {
		afterUnlock.erase(afterUnlock.begin());
	}
	afterUnlock.push_back(std::move(f));
}

bool MainWindow::filterLockedKeys(MSG& msg) {
	if(!locked) {
		return false;
	}
	// Keys for other windows, such as a dialog, are theirs.
	if(msg.hwnd != handle() && !::IsChild(handle(), msg.hwnd)) {
		return false;
	}

	if(!::IsChild(lockPanel->handle(), msg.hwnd)) {
		// The focus is in the hidden client (a tab that opened took it, say). Hand the key to the
		// password box, so nothing typed reaches a chat and no shortcut runs.
		lockPassword->setFocus();
		msg.hwnd = lockPassword->handle();
	}

	if(msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
		tryUnlock();
		return true;
	}

	// The panel's own keys (typing, Tab, Alt+U, Alt+F4) and never the client's shortcuts, which
	// would otherwise run from the accelerator tables of the windows behind the panel.
	if(!::IsDialogMessage(lockPanel->handle(), &msg)) {
		::TranslateMessage(&msg);
		::DispatchMessage(&msg);
	}
	return true;
}

bool MainWindow::confirmExit() {
	if(SETTING(LOCK_PASSWORD_TO_EXIT) && hasLockPassword()) {
		// The prompt is centered on the main window; bring that back from the tray first.
		if(isIconic() || !getVisible()) {
			handleRestore();
		}

		ParamDlg dlg(this, T_("Exit DC++"), T_("Lock password"), Util::emptyStringT, true);
		if(dlg.run() != IDOK) {
			return false;
		}
		auto password = dlg.getValue();
		const bool match = !password.empty() && checkLockPassword(password);
		wipe(password);
		if(!match) {
			dwt::MessageBox(this).show(T_("Wrong password. DC++ keeps running."), _T(APPNAME) _T(" ") _T(VERSIONSTRING),
				dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONEXCLAMATION);
		}
		return match;
	}

	return !SETTING(CONFIRM_EXIT) || dwt::MessageBox(this).show(T_("Really exit?"), _T(APPNAME) _T(" ") _T(VERSIONSTRING),
		dwt::MessageBox::BOX_YESNO, dwt::MessageBox::BOX_ICONQUESTION) == IDYES;
}

bool MainWindow::handleMessage(const MSG& msg, LRESULT& retVal) {
	if(msg.message == WM_SYSCOMMAND && (msg.wParam & 0xFFF0) == SC_MINIMIZE) {
		// Lock before Windows minimizes the window, so the taskbar's snapshot of it shows the
		// lock panel rather than the chat that was open.
		lockOnMinimize();
	} else if(msg.message == WM_ENABLE && msg.wParam && lockPending) {
		callAsync([this] {
			if(lockPending) {
				lockPending = false;
				lock();
			}
		});
	}

	bool handled = dwt::Window::handleMessage(msg, retVal);
	if(!handled && msg.message == WM_COMMAND && tabs) {
		handled = tabs->handleMessage(msg, retVal);
	}
	return handled;
}

void MainWindow::handleTrayContextMenu() {
	auto menu = addChild(ControlSeeds::menu);

	menu->appendItem(T_("Show"), [this] { handleRestore(); }, IconManager::menuIcon(IDI_DCPP), true, true);
	// While locked, the tray offers only what the lock panel and exiting already allow.
	if(!locked) {
		menu->appendItem(T_("Open downloads directory"), [this] { handleOpenDownloadsDir(); }, IconManager::menuIcon(IDI_OPEN_DL_DIR));
		menu->appendSeparator();
		menu->appendItem(T_("Settings"), [this] { handleSettings(); }, IconManager::menuIcon(IDI_SETTINGS));
		fillLimiterMenu(menu->appendPopup(T_("Download limit"), IconManager::menuIcon(IDI_DLIMIT), false), false);
		fillLimiterMenu(menu->appendPopup(T_("Upload limit"), IconManager::menuIcon(IDI_ULIMIT), false), true);
	}
	menu->appendSeparator();
	menu->appendItem(T_("Exit"), [this] { close(true); }, IconManager::menuIcon(IDI_EXIT));

	POINT pt;
	::GetCursorPos(&pt);
	menu->open(dwt::ScreenCoordinate(dwt::Point(pt)), TPM_BOTTOMALIGN|TPM_LEFTBUTTON|TPM_RIGHTBUTTON);
}

void MainWindow::handleTrayClicked() {
	if(isIconic()) {
		handleRestore();
	} else {
		lockOnMinimize();
		minimize();
	}
}

void MainWindow::handleTrayUpdate() {
	notifier->setTooltip(Text::toT(str(F_("D: %1%/s (%2%)\r\nU: %3%/s (%4%)") %
		Util::formatBytes(DownloadManager::getInstance()->getRunningAverage()) %
		DownloadManager::getInstance()->getDownloadCount() %
		Util::formatBytes(UploadManager::getInstance()->getRunningAverage()) %
		UploadManager::getInstance()->getUploadCount())));
}

void MainWindow::handleWhatsThis() {
	sendMessage(WM_SYSCOMMAND, SC_CONTEXTHELP);
}

void MainWindow::on(PrivateChatManagerListener::PrivateMessage, const ChatMessage& message, const HintedUser& user,
	const string& connectionToken, bool fromBot) noexcept
{
	callAsync([this, message, user, connectionToken, fromBot] {
		if(closing()) {
			PrivateChatManager::getInstance()->releasePMConn(user.user, connectionToken, true);
			return;
		}
		if(message.from == ClientManager::getInstance()->getMe() &&
			!PrivateFrame::isOpen(user.user))
		{
			// An outgoing echo may arrive after its originating tab has closed.
			// Preserve any channel that preClosing intentionally parked, but do
			// not recreate a window solely for the stale local echo.
			return;
		}
		// Always deliver the queued message. A frame may have opened after the
		// manager posted this UI task, in which case isOpen() alone would skip it.
		auto opened = PrivateFrame::gotMessage(getTabView(), message, user.hint, fromBot);
		PrivateFrame::handlePMConnection(user, connectionToken);
		PrivateFrame::handlePMMessage(user, connectionToken, message);

		// Remove only the parked connection that delivered this message. A newer
		// channel may have replaced it before this UI task was dispatched.
		// If this exact channel is still parked, the frame did not adopt it
		// (for example, it opened during the connection handoff). It has no
		// remaining owner and must be disconnected.
		PrivateChatManager::getInstance()->releasePMConn(user.user, connectionToken, true);

		if(opened) {
			TrayPM();
		}
	});
}

void MainWindow::on(PrivateChatManagerListener::PMConnection, const HintedUser& user,
	const string& connectionToken) noexcept
{
	callAsync([this, user, connectionToken] {
		if(closing()) {
			PrivateChatManager::getInstance()->releasePMConn(user.user, connectionToken, true);
			return;
		}

		PrivateFrame::handlePMConnection(user, connectionToken);
	});
}

void MainWindow::on(PrivateChatManagerListener::PMI, const HintedUser& user,
	const string& connectionToken, const AdcCommand& cmd) noexcept
{
	callAsync([this, user, connectionToken, cmd] {
		if(closing()) {
			PrivateChatManager::getInstance()->releasePMConn(user.user, connectionToken, true);
			return;
		}

		PrivateFrame::handlePMI(user, connectionToken, cmd);
	});
}

void MainWindow::on(HttpManagerListener::Failed, HttpConnection* c, const string&) noexcept {
	if(c == conns[CONN_VERSION]) {
		conns[CONN_VERSION] = nullptr;
		callAsync([this] { completeVersionUpdate(false, Util::emptyString); });
	}
}
void MainWindow::on(HttpManagerListener::Complete, HttpConnection* c, OutputStream* stream) noexcept {
	if(c == conns[CONN_VERSION]) {
		conns[CONN_VERSION] = nullptr;
		auto str = static_cast<StringOutputStream*>(stream)->getString();
		callAsync([str, this] { completeVersionUpdate(true, str); });
	}
}

void MainWindow::on(HttpManagerListener::ResetStream, HttpConnection*) noexcept {
}

void MainWindow::on(LogManagerListener::Message, const LogMessagePtr& message) noexcept {
	if(message)
		callAsync([=] { statusMessage(message->getTime(), message->getText()); });
}

void MainWindow::on(QueueManagerListener::Finished, QueueItem* qi, const string& dir, int64_t speed) noexcept {
	if(qi->isSet(QueueItem::FLAG_CLIENT_VIEW)) {
		if(qi->isSet(QueueItem::FLAG_USER_LIST)) {
			auto file = qi->getListName();
			auto user = qi->getDownloads()[0]->getHintedUser();
			callAsync([this, file, dir, user, speed] {
				DirectoryListingFrame::openWindow(getTabView(), Text::toT(file), Text::toT(dir), user, speed);
				Notifications::notify(Notifications::NOTIFICATION_FINISHED_FL, Text::toT(Util::getFileName(file)), [=] {
					DirectoryListingFrame::activateWindow(user);
				});
			});

		} else if(qi->isSet(QueueItem::FLAG_TEXT)) {
			auto file = qi->getTarget();
			callAsync([this, file] {
				TextFrame::openWindow(getTabView(), file, true, true);
			});
		}
	}

	if(!qi->isSet(QueueItem::FLAG_USER_LIST)) {
		auto file = qi->getTarget();
		callAsync([this, file] {
			Notifications::notify(Notifications::NOTIFICATION_FINISHED_DL, Text::toT(file), [=] {
				FinishedDLFrame::focusFile(getTabView(), file);
			});
		});
	}
}

void MainWindow::on(QueueManagerListener::PartialList, const HintedUser& aUser, const string& text) noexcept {
	callAsync([this, aUser, text] { DirectoryListingFrame::openWindow(getTabView(), aUser, text, 0); });
}

void MainWindow::openWindow(const string& id, const WindowParams& params) {
	if(0);
#define compare_id(frame) else if(frame::id == id) frame::parseWindowParams(getTabView(), params)
	compare_id(HubFrame);
	compare_id(BBSFrame);
	compare_id(PrivateFrame);
	compare_id(DirectoryListingFrame);
	compare_id(PublicHubsFrame);
	compare_id(FavHubsFrame);
	compare_id(UsersFrame);
	compare_id(QueueFrame);
	compare_id(FinishedDLFrame);
	compare_id(FinishedULFrame);
	compare_id(ADLSearchFrame);
	compare_id(NotepadFrame);
	compare_id(SystemFrame);
	compare_id(StatsFrame);
	compare_id(TextFrame);
	compare_id(ACFrame);
	compare_id(ExperimentalFrame);
#undef compare_id
}

void MainWindow::refreshGeo() {
	HubFrame::refreshCountries();
	SearchFrame::refreshCountries();
	if(transfers)
		transfers->refreshCountries();
}
