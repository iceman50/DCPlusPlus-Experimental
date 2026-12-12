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

#ifndef DCPLUSPLUS_WIN32_MAIN_WINDOW_H
#define DCPLUSPLUS_WIN32_MAIN_WINDOW_H

#include <win32/util/GeoIPUpdate.h>
#include <dcpp/user/HintedUser.h>
#include <unordered_map>
#include <dcpp/util/Util.h>
#include <win32/frames/private_transfer/PrivateSendNotifications.h>
#include <win32/util/ThemeManager.h>
#include <atomic>
#include <typeinfo>
#include <vector>

#include <dcpp/forward.h>

#include <dcpp/connection/http/HttpManagerListener.h>
#include <dcpp/events/LogManagerListener.h>
#include <dcpp/private_chat/PrivateChatManagerListener.h>
#include <dcpp/queue/QueueManagerListener.h>
#include <dcpp/user/User.h>
#include <dcpp/recents/WindowInfo.h>

#include <dwt/widgets/Window.h>

#include <win32/forward.h>
#include <win32/frames/AspectStatus.h>

using std::function;
using std::unique_ptr;

class MainWindow :
	public dwt::Window,
	public AspectStatus<MainWindow>,
	private HttpManagerListener,
	private LogManagerListener,
	private PrivateChatManagerListener,
	private QueueManagerListener
{
public:
	enum Status {
		STATUS_STATUS,
		STATUS_AWAY,
		STATUS_PRIVATE_SEND,
		STATUS_COUNTS,
		STATUS_SLOTS,
		STATUS_SHARE_SIZE,
		STATUS_FILES_SHARED,
		STATUS_DOWN_TOTAL,
		STATUS_UP_TOTAL,
		STATUS_DOWN_DIFF,
		STATUS_UP_DIFF,
		STATUS_DOWN_LIMIT,
		STATUS_UP_LIMIT,
		STATUS_DUMMY,
		STATUS_LAST
	};

	TabViewPtr getTabView() { return tabs; }

	virtual bool handleMessage( const MSG & msg, LRESULT & retVal );

	MainWindow();

	virtual ~MainWindow();

	void handleSettings();
	/** Open Settings on the page of this type. */
	void openSettings(const std::type_info& page);

	static void addPluginCommand(const string& guid, const tstring& text, function<void ()> command, const tstring& icon);
	static void removePluginCommand(const string& guid, const tstring& text);
	void refreshPluginMenu();

	/** show a balloon popup. refer to the dwt::Notification::addMessage doc for info about parameters. */
	void notify(const tstring& title, const tstring& message, function<void ()> callback = nullptr, const dwt::IconPtr& balloonIcon = nullptr);
	void setStaticWindowState(const string& id, bool open);
	void TrayPM();
	void openPrivateSend(const HintedUser& peer, const string& transfer = Util::emptyString);

	bool closing() const { return stopperThread != 0; }

	/** Hide the client behind the password panel until the lock password is entered. Returns
	 * false when no lock password is set. While a modal dialog is open, the lock waits for it to
	 * close. */
	bool lock();
	bool isLocked() const { return locked; }
	/// Whether a usable lock password is stored.
	static bool hasLockPassword();
	/// Whether the text is the lock password.
	static bool checkLockPassword(const tstring& password);

	/** Download the GeoIP database again after its source or credentials changed. */
	void geoSettingsChanged();
	/** Show changed theme settings everywhere: fonts, colors, the toolbar's theme picker. */
	void themeChanged(const string& previousFont, const string& previousUploadFont, const string& previousDownloadFont);
	/** List the themes in the toolbar's theme picker again. */
	void reloadThemes();

	/** A toolbar layout (TOOLBAR) with the Experimental button: unchanged when it has one, otherwise
	with the button after Settings, or at the end when Settings isn't there either. */
	static string withExperimentalButton(const string& layout);
	/** Give a toolbar layout saved before the Experimental button existed that button, once. */
	static void addExperimentalToolbarButton();

private:
	class DirectoryListInfo {
	public:
		DirectoryListInfo(const UserPtr& aUser, const tstring& aFile, const tstring& aDir, int64_t aSpeed) : user(aUser), file(aFile), dir(aDir), speed(aSpeed) { }
		UserPtr user;
		tstring file;
		tstring dir;
		int64_t speed;
	};
	class DirectoryBrowseInfo {
	public:
		DirectoryBrowseInfo(const UserPtr& ptr, string aText) : user(ptr), text(aText) { }
		UserPtr user;
		string text;
	};

	struct {
		tstring homepage;
		tstring bugs;
		tstring community;
		tstring pluginrepo;
	} links;

	enum {
		TIMER_STATUS,
		TIMER_SAVE,
		TIMER_GEO
	};

	enum {
		CONN_VERSION,

		CONN_LAST
	};

	RebarPtr rebar;
	SplitterContainerPtr paned;
	MenuPtr mainMenu;
	Menu* pluginMenu;
	Menu* viewMenu;
	TransferView* transfers;
	ToolBarPtr toolbar;
	ComboBoxPtr themeSelector = nullptr;
	GridPtr themeBand = nullptr;
	std::vector<ThemeManager::Theme> themePresets;
	TabViewPtr tabs;

	typedef unordered_map<string, unsigned> ViewIndexes;
	ViewIndexes viewIndexes; /// indexes of menu commands of the "View" menu that open static windows

	bool tray_pm;

	/* sorted list of plugin commands. static because they may be added before the window has
	actually been created.
	plugin GUID -> { command name -> pair<callback, icon path> } */
	static unordered_map<string, map<tstring, pair<function<void ()>, tstring>, noCaseStringLess>> pluginCommands;

	std::atomic<HttpConnection*> conns[CONN_LAST];

	GeoIPUpdate geoUpdater;
	HANDLE stopperThread;

	uint64_t lastUp;
	uint64_t lastDown;
	uint64_t lastTick;
	uint64_t lastGetShare;
	
	bool away;
	bool awayIdle;
	bool fullSlots;
	bool privateSendBlink;
	bool privateSendOpen;
	PrivateSendNotifications privateSendNotifications;

	dwt::Application::FilterIter filterIter;
	dwt::Application::FilterIter keyboardFilterIter;
	dwt::NotificationPtr notifier;

	// Password lock. While locked, the menu, toolbar, tabs, transfers and status bar are hidden
	// and lockPanel fills the window.
	GridPtr lockPanel;
	LabelPtr lockTitle;
	LabelPtr lockHint;
	TextBoxPtr lockPassword;
	ButtonPtr lockButton;
	LabelPtr lockError;
	dwt::FontPtr lockTitleFont;
	bool locked;
	bool lockPending; ///< lock once the open modal dialog closes
	bool lockedRebar; ///< whether to show the rebar again on unlock
	bool lockedStatus; ///< whether to show the status bar again on unlock
	tstring tabsTitle; ///< the active tab's title, kept for the caption while locked
	std::vector<function<void ()>> afterUnlock; ///< actions held back until the client is unlocked

	const std::type_info* settingsPage = nullptr; ///< the page the next Settings opens on

	void initWindow();
	void initMenu();
	void initToolbar();
	void initThemeSelector();
	void applyTheme(const ThemeManager::Theme& theme);
	void refreshAppearance(const string& previousFont, const string& previousUploadFont, const string& previousDownloadFont);
	void initStatusBar();
	void initTabs();
	void initTransfers();
	void initTray();

	// User actions
	void handleFavHubsDropDown(const dwt::ScreenCoordinate& pt);
	void handleRecent(const dwt::ScreenCoordinate& pt);
	void handleConfigureRecent(const string& id, const tstring& title);
	void handlePlugins(const dwt::ScreenCoordinate& pt);
	void handlePluginSettings();
	void handleLimiterMenu(bool upload);
	void handleQuickConnect();
	void handleConnectFavHubGroup();
	void handleOpenFileList();
	void handleRefreshFileList();
	void handleMatchAll();
	void handleOpenDownloadsDir();
	void handleCloseFavGroup(bool reversed);
	void handleAbout();
	void handleHashProgress();
	void handleWhatsThis();
	void handleSize();
	void handleActivate(bool active);
	LRESULT handleEndSession();
	void handleToolbarCustomized();
	bool handleToolbarContextMenu(const dwt::ScreenCoordinate& pt);
	void handleToolbarSize(int size);
	void switchMenuBar();
	void switchToolbar();
	void switchTransfers();
	void switchStatus();
	void handleSlotsMenu();
	void handleReconnect();
	void forwardHub(void (HubFrame::*f_t)());
	void handleTaskbarOverlay();

	// Other events
	void handleSized(const dwt::SizedEvent& sz);
	void handleMinimized();
	LRESULT handleActivateApp(WPARAM wParam);
	LRESULT handleCopyData(LPARAM lParam);
	LRESULT handleWhereAreYou();

	void handleTabsTitleChanged(const tstring& title);
	void updateTitle();

	void initLockPanel();
	void refreshLockFonts();
	void lockOnMinimize();
	void tryUnlock();
	void unlock();
	void runUnlocked(function<void ()> f);
	bool filterLockedKeys(MSG& msg);
	bool confirmExit();

	void handleTrayContextMenu();
	void handleTrayClicked();
	void handleTrayUpdate();

	void openWindow(const string& id, const WindowParams& params);
	void layout();
	void updateStatus();
	void updatePrivateSend();
	void handlePrivateSend();
	void updateAwayStatus();
	void addPluginCommands(Menu* menu);
	void showPortsError(const string& port);
	void setSaveTimer();
	void saveSettings();
	void saveWindowSettings();
	void parseCommandLine(const tstring& line);
	bool chooseFavHubGroup(const tstring& title, tstring& group);
	void fillLimiterMenu(Menu* menu, bool upload);
	void statusMessage(time_t t, const string& m);

	void completeVersionUpdate(bool success, const string& result);
	void checkGeoUpdate();
	void refreshGeo();
	void updateGeo();

	bool filter(MSG& msg);

	bool handleClosing();
	void handleRestore();

	static DWORD WINAPI stopper(void* p);

	// HttpManagerListener
	void on(HttpManagerListener::Failed, HttpConnection*, const string&) noexcept;
	void on(HttpManagerListener::Complete, HttpConnection*, OutputStream*) noexcept;
	void on(HttpManagerListener::ResetStream, HttpConnection*) noexcept;

	// LogManagerListener
	void on(LogManagerListener::Message, const LogMessagePtr& message) noexcept;

	// PrivateChatManagerListener
	void on(PrivateChatManagerListener::PrivateMessage, const ChatMessage& message, const HintedUser& user,
		const string& connectionToken, bool fromBot) noexcept;
	void on(PrivateChatManagerListener::PMConnection, const HintedUser& user,
		const string& connectionToken) noexcept;
	void on(PrivateChatManagerListener::PMI, const HintedUser& user,
		const string& connectionToken, const AdcCommand& cmd) noexcept;

	// QueueManagerListener
	void on(QueueManagerListener::Finished, QueueItem* qi, const string& dir, int64_t speed) noexcept;
	void on(QueueManagerListener::PartialList, const HintedUser&, const string& text) noexcept;
};

#endif // !defined(MAIN_FRM_H)
