/* Copyright (C) 2026 iceman50. GPL-3.0-or-later. */

#include "stdafx.h"
#include <win32/util/UiServices.h>
#include <win32/util/ControlSeeds.h>
#include <win32/util/ImageLists.h>

#include <win32/util/CountryFlags.h>
#include <win32/resource.h>
#include <win32/util/GeoIPUpdate.h>
#include <win32/SingleInstance.h>
#include <win32/components/TypedTable.h>
#include <win32/settings/AppearancePage.h>
#include <win32/frames/private_transfer/PrivateSendDlg.h>
#define private public
#define protected public
#include <win32/frames/experimental/ExperimentalFrame.h>
#include <win32/frames/experimental/ExperimentalTabs.h>
#undef protected
#include <dcpp/hub/NmdcHub.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/connection/UserConnection.h>
#include <win32/frames/private_chat/PrivateFrame.h>
#undef private
#include <dcpp/plugins/PluginManager.h>
#include <win32/ChatCommands.h>
#include <win32/util/SystemStats.h>
#include <dcpp/message/RichText.h>
#include <win32/frames/private_chat/MessageOutboxDlg.h>
#include <dcpp/private_chat/PrivateChatManager.h>
#include <dcpp/private_chat/MessageOutboxManager.h>
#include <dcpp/recents/WindowManager.h>
#include <dwt/widgets/TabView.h>
#include <dwt/widgets/Button.h>
#include <win32/TransferView.h>

#include <dcpp/transfer/private/DirectTransferManager.h>
#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/core/crypto/CryptoManager.h>

#include <win32/util/IconManager.h>

#include <dwt/widgets/TabView.h>
#include <dcpp/connection/http/HttpManager.h>
#include <dcpp/connection/http/HttpConnection.h>
#include <dcpp/core/geo/GeoManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/hash/HashManager.h>
#include <dcpp/search/SearchManager.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/transfer/upload/UploadManager.h>
#include <dcpp/transfer/download/DownloadManager.h>
#include <dcpp/queue/QueueManager.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/user/UserMatchManager.h>
#include <atomic>
#include <dcpp/core/io/File.h>
#include <dcpp/core/localization/ResourceManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dwt/Appearance.h>
#include <dwt/Application.h>
#include <dwt/widgets/Window.h>
#include <dwt/widgets/TableTree.h>
#include <cstdio>
#include <stdexcept>

const UINT SingleInstance::WMU_WHERE_ARE_YOU = WM_APP + 178;

namespace {

void check(bool value, const char* message) {
	if(!value)
		throw std::runtime_error(message);
}

HWND findCaption(HWND parent, const wchar_t* caption) {
	struct Search { const wchar_t* caption; HWND found = nullptr; } search { caption };
	EnumChildWindows(parent, [](HWND child, LPARAM data) -> BOOL {
		auto& search = *reinterpret_cast<Search*>(data);
		wchar_t text[256] {};
		GetWindowTextW(child, text, std::size(text));
		if(std::wstring(text) == search.caption) { search.found = child; return FALSE; }
		return TRUE;
	}, reinterpret_cast<LPARAM>(&search));
	return search.found;
}

struct TransferEvents :
	HttpManagerListener
{
	std::atomic<unsigned> added { 0 }, bytes { 0 }, completed { 0 }, failed { 0 };

	void on(Added, HttpConnection*) noexcept override { ++added; }

	void on(Updated, HttpConnection*, const uint8_t*, size_t n) noexcept override { bytes += static_cast<unsigned>(n); }

	void on(Complete, HttpConnection*, OutputStream*) noexcept override { ++completed; }

	void on(Failed, HttpConnection*, const std::string&) noexcept override { ++failed; }
};

struct Row {
	tstring text[2];
	int flag;

	const tstring& getText(int col) const { return text[col]; }

	int getImage(int col) const { return col == 1 ? flag : -1; }
};

template <class Table> void verify(Table* table, int row, int expected) {
	LVITEM item { LVIF_IMAGE, row, 1 };
	check(ListView_GetItem(table->handle(), &item) != FALSE, "Could not retrieve country subitem");
	check(item.iImage == expected, "Country subitem lost its callback image");
}

void snapshot(HWND window, const std::string& path, bool includeFrame = false) {
	RECT rect;
	GetClientRect(window, &rect);
	if(includeFrame) {
		GetWindowRect(window, &rect);
		rect.right -= rect.left;
		rect.bottom -= rect.top;
		rect.left = rect.top = 0;
	}

	auto dc = GetDC(window), memory = CreateCompatibleDC(dc);
	BITMAPINFO info {};
	info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	info.bmiHeader.biWidth = rect.right;
	info.bmiHeader.biHeight = -rect.bottom;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	void* pixels = nullptr;
	auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
	check(bitmap != nullptr, "Cannot capture GeoIP settings layout");
	auto old = SelectObject(memory, bitmap);
	SendMessage(window, WM_PRINT, reinterpret_cast<WPARAM>(memory),
		PRF_CLIENT | PRF_CHILDREN | PRF_ERASEBKGND | (includeFrame ? PRF_NONCLIENT : 0));
	BITMAPFILEHEADER header {};
	header.bfType = 0x4D42;
	header.bfOffBits = sizeof(header) + sizeof(info.bmiHeader);
	header.bfSize = header.bfOffBits + rect.right * rect.bottom * 4;
	dcpp::File output(path, dcpp::File::WRITE, dcpp::File::CREATE | dcpp::File::TRUNCATE);
	output.write(&header, sizeof(header));
	output.write(&info.bmiHeader, sizeof(info.bmiHeader));
	output.write(pixels, rect.right * rect.bottom * 4);
	SelectObject(memory, old);
	DeleteObject(bitmap);
	DeleteDC(memory);
	ReleaseDC(window, dc);
}

void verifyPrivateSendIndicator(dwt::Window* window, dwt::Application& app) {
	for(auto mode : { dwt::Appearance::Mode::Light, dwt::Appearance::Mode::Dark }) {
		app.getAppearance().configure(mode, dwt::Appearance::defaultPalette());
		auto status = window->addChild(dwt::StatusBar::Seed(3, 0, false));
		status->setText(0, L"Ready");
		status->setIcon(1, IconManager::statusIcon(IDI_FILE));
		status->setText(1, L"2");
		status->setText(2, L"Other status");
		status->refresh();
		RECT original {};
		SendMessage(status->handle(), SB_GETRECT, 1, reinterpret_cast<LPARAM>(&original));
		for(unsigned i = 0; i < 6; ++i) {
			status->setIcon(1, i % 2 ? IconManager::statusIcon(IDI_FILE) : nullptr);
			RECT current {};
			SendMessage(status->handle(), SB_GETRECT, 1, reinterpret_cast<LPARAM>(&current));
			check(EqualRect(&original, &current), "Flashing the private offer icon moved status fields");
		}
		bool clicked = false;
		status->onClicked(1, [&clicked] { clicked = true; });
		// StatusBar hit testing uses GetMessagePos. Align the off-screen fixture
		// with that message position without moving the user's cursor.
		const auto bounds = window->getWindowRect();
		const auto messagePoint = dwt::Point::fromLParam(GetMessagePos());
		POINT target { (original.left + original.right) / 2, (original.top + original.bottom) / 2 };
		ClientToScreen(status->handle(), &target);
		window->resize(dwt::Rectangle(bounds.pos.x + messagePoint.x - target.x, bounds.pos.y, bounds.width(), bounds.height()));
		const auto point = MAKELPARAM((original.left + original.right) / 2, (original.top + original.bottom) / 2);
		SendMessage(status->handle(), WM_LBUTTONDOWN, MK_LBUTTON, point);
		SendMessage(status->handle(), WM_LBUTTONUP, 0, point);
		window->resize(bounds);
		check(clicked, "Private offer status icon did not dispatch its click");
		DestroyWindow(status->handle());
	}
}

void verifyPrivateSendPM(dwt::Window* window, dwt::Application& app) {
	SettingsManager::getInstance()->set(SettingsManager::STATUS_IN_CHAT, false);
	SettingsManager::getInstance()->set(SettingsManager::MAX_PM_WINDOWS, 1);
	SettingsManager::getInstance()->set(SettingsManager::PM_LAST_LOG_LINES, 0);
	SettingsManager::getInstance()->set(SettingsManager::LOG_PRIVATE_CHAT, true);
	auto tabs = window->addChild(dwt::TabView::Seed());
	tabs->resize(dwt::Rectangle(0, 0, 620, 240));
	const HintedUser first(UserPtr(new User(CID::generate())), "adcs://private-test.invalid");
	const HintedUser second(UserPtr(new User(CID::generate())), first.hint);
	const tstring notice = L"Private Send: <literal & file.txt> (2 KB)";
	check(PrivateFrame::privateSendNotice(tabs, first, notice), "Private offer did not create a PM");
	check(PrivateFrame::isOpen(first.user), "Private offer PM was not registered");
	check(!PrivateFrame::privateSendNotice(tabs, second, notice), "Private offer bypassed the PM window limit");
	for(unsigned i = 0; i < 200; ++i)
		app.dispatch();

	bool found = false;
	EnumChildWindows(tabs->handle(), [](HWND child, LPARAM value) -> BOOL {
		wchar_t text[4096] {};
		GetWindowTextW(child, text, std::size(text));
		if(std::wstring(text).find(L"Private Send: <literal & file.txt> (2 KB)") != std::wstring::npos)
			*reinterpret_cast<bool*>(value) = true;
		return TRUE;
	}, reinterpret_cast<LPARAM>(&found));
	check(found, "Private offer text was lost, interpreted as markup, or hidden by STATUS_IN_CHAT");
	const auto frame = static_cast<PrivateFrame*>(tabs->getChildren().front());
	{
		// A hub accepts online messages but deliberately never completes CCPM.
		class SilentHub : public NmdcHub {
		public:
			explicit SilentHub(const string& url) : NmdcHub(url) { }
			string attempt, message;
			void connect(const OnlineUser&, const string& token, ConnectionType) override { attempt = token; }
			bool privateMessage(const OnlineUser&, const string& text, bool, bool, bool) override { message = text; return true; }
		} hub(first.hint);
		OnlineUser presence(first.user, hub, 1);
		presence.getIdentity().set("SU", "CCPM");
		first.user->setFlag(User::TLS);
		auto cm = ClientManager::getInstance();
		cm->onlineUsers.emplace(first.user->getCID(), &presence);
		auto settings = SettingsManager::getInstance();
		const auto enabled = SETTING(ENABLE_CCPM), automatic = SETTING(ALWAYS_CCPM);
		settings->set(SettingsManager::ENABLE_CCPM, true);
		settings->set(SettingsManager::ALWAYS_CCPM, true);
		MessageOutboxManager::getInstance()->setEnabled(true);
		frame->online = true;
		frame->startCC();
		check(!hub.attempt.empty() && frame->ccpmAttemptToken == hub.attempt, "Silent hub did not leave a tracked CCPM attempt");
		check(frame->sendMessage(L"online while connecting", false, false, true), "Online message failed during CCPM setup");
		check(hub.message == "online while connecting", "Online message did not reach the original hub during CCPM setup");
		frame->outboxRequireDirect = true;
		check(frame->sendMessage(L"online while reconnecting", false, false, true) && hub.message == "online while reconnecting",
			"Remembered CCPM route prevented online hub delivery during reconnection");
		frame->outboxRequireDirect = false;
		check(MessageOutboxManager::getInstance()->getStore().list().empty(), "Online message was incorrectly queued");
		settings->set(SettingsManager::ALWAYS_CCPM, false);
		frame->failCCPMAttempt("stale-attempt", L"stale failure");
		check(frame->ccpmAttemptToken == hub.attempt, "Stale failure cancelled the current CCPM attempt");
		frame->failCCPMAttempt(hub.attempt, L"Connection timed out after 30 seconds");
		check(frame->ccpmAttemptToken.empty() && !frame->autoCCPMReconnectScheduled && !frame->acceptCCPMConnections,
			"Manual CCPM timeout left a pending attempt or scheduled a retry");
		check(frame->lastStatus.find(L"timed out") != tstring::npos, "CCPM timeout was not reported");
		cm->onlineUsers.erase(first.user->getCID());
		frame->online = false;
		frame->nextAutoCCPMAttempt = 0;
		MessageOutboxManager::getInstance()->setEnabled(false);
		settings->set(SettingsManager::ENABLE_CCPM, enabled);
		settings->set(SettingsManager::ALWAYS_CCPM, automatic);
	}
	{
		auto settings = SettingsManager::getInstance();
		const auto enabled = SETTING(ENABLE_CCPM), automatic = SETTING(ALWAYS_CCPM);
		settings->set(SettingsManager::ENABLE_CCPM, true);
		settings->set(SettingsManager::ALWAYS_CCPM, true);
		frame->online = true;
		frame->nextAutoCCPMAttempt = GET_TICK() + 60000;
		frame->scheduleAutoCCPMReconnect();
		check(frame->autoCCPMReconnectScheduled, "CCPM retry timer was not scheduled");
		frame->closeCC();
		check(!frame->autoCCPMReconnectScheduled && !frame->allowAutoCCPM && !frame->acceptCCPMConnections,
			"Disconnect did not cancel pending CCPM attempts");
		frame->startCC(true);
		check(!frame->autoCCPMReconnectScheduled, "Cancelled CCPM attempt restarted itself");
		settings->set(SettingsManager::ENABLE_CCPM, false);
		frame->startCC();
		check(!frame->acceptCCPMConnections, "Disabled CCPM accepted an explicit connection attempt");
		settings->set(SettingsManager::ENABLE_CCPM, true);
		frame->startCC();
		check(frame->acceptCCPMConnections, "Explicit retry did not reopen CCPM admission");
		frame->online = false;
		UserConnection channel(false);
		frame->conn.store(&channel);
		frame->connToken = "test-ccpm";
		PrivateFrame::handlePMI(first, "test-ccpm", AdcCommand("CPMI SN1 TP1 AC0 QU1"));
		check(!frame->allowAutoCCPM && !frame->remoteTyping, "Combined PMI lost auto-connect or quit flags");
		ConnectionQueueItem removed(first, CONNECTION_TYPE_PM, "test-ccpm");
		removed.setLastError("TLS test reason");
		frame->on(ConnectionManagerListener::Removed(), &removed);
		for(unsigned i = 0; i < 20; ++i) app.dispatch();
		check(frame->lastStatus.find(L"TLS test reason") != tstring::npos, "CCPM disconnect reason was lost");
		frame->outboxRequireDirect = false;
		frame->allowAutoCCPM = true;
		settings->set(SettingsManager::ENABLE_CCPM, enabled);
		settings->set(SettingsManager::ALWAYS_CCPM, automatic);
	}
	HWND pmStatus = nullptr;
	EnumChildWindows(frame->handle(), [](HWND child, LPARAM value) -> BOOL {
		if(dwt::hwnd_cast<dwt::StatusBar*>(child)) {
			*reinterpret_cast<HWND*>(value) = child;
			return FALSE;
		}
		return TRUE;
	}, reinterpret_cast<LPARAM>(&pmStatus));
	check(pmStatus != nullptr, "PM status bar is missing");
	check(SendMessage(pmStatus, SB_GETPARTS, 0, 0) == PrivateFrame::STATUS_LAST, "PM private-send status part is missing");
	check(SendMessage(pmStatus, SB_GETICON, PrivateFrame::STATUS_PRIVATE_SEND, 0) == 0,
		"Unavailable private send exposes an icon");
	RECT privatePart {};
	SendMessage(pmStatus, SB_GETRECT, PrivateFrame::STATUS_PRIVATE_SEND, reinterpret_cast<LPARAM>(&privatePart));
	check(privatePart.right <= privatePart.left, "Unavailable private send reserves status-bar space");
	SettingsManager::getInstance()->set(SettingsManager::ENABLE_PRIVATE_SEND, true);
	frame->updatePrivateSendAvailability();
	check(SendMessage(pmStatus, SB_GETICON, PrivateFrame::STATUS_PRIVATE_SEND, 0) != 0,
		"Private Send shortcut is hidden before the channel/contact is ready");
	SettingsManager::getInstance()->set(SettingsManager::ENABLE_PRIVATE_SEND, false);
	frame->updatePrivateSendAvailability();
	const auto params = frame->getWindowParams();
	check(File::getSize(params.at("LogPath").content) == -1, "Private offer leaked into the ordinary PM log");
	check(PrivateFrame::privateSendNotice(tabs, first, L"Second private file"), "Existing PM rejected another offer at the window limit");
	auto outbox = MessageOutboxManager::getInstance();
	check(!frame->sendMessage(L"offline", false, false, true), "Offline messages should be opt-in");
	outbox->setEnabled(true);
	check(!frame->sendMessage(L"automatic reply"), "Automatic messages must not enter the outbox");
	check(frame->sendMessage(L"saved offline message", false, false, true), "Offline composer message was not queued");
	check(outbox->getStore().list().size() == 1, "Composer queued the wrong number of messages");
	check(outbox->getStore().list()[0].hub == first.hint, "Composer did not preserve the original hub");
	SettingsManager::getInstance()->set(SettingsManager::ALWAYS_CCPM, true);
	check(frame->sendMessage(L"encrypted offline message", false, false, true), "Encrypted offline message was not queued");
	check(outbox->getStore().list()[1].direct, "Encrypted offline message lost its route requirement");
	SettingsManager::getInstance()->set(SettingsManager::ALWAYS_CCPM, false);
	outbox->setEnabled(false);
	PrivateFrame::closeAll(false);
	for(unsigned i = 0; i < 200; ++i)
		app.dispatch();
	check(!PrivateFrame::isOpen(first.user), "Private offer PM did not close cleanly");
	check(outbox->getStore().list().size() == 2, "Closing a PM lost its pending messages");
	{
		// Create the real dialog without showing it or touching the user's desktop.
		MessageOutboxDlg dialog(window);
		dialog.create(dwt::ModalDialog::Seed(dwt::Point(850, 480)));
		struct Controls { HWND list = nullptr, cancel = nullptr; } controls;
		EnumChildWindows(dialog.handle(), [](HWND child, LPARAM data) -> BOOL {
			auto& controls = *reinterpret_cast<Controls*>(data);
			wchar_t text[128] {};
			GetWindowTextW(child, text, std::size(text));
			if(dwt::hwnd_cast<dwt::Table*>(child)) controls.list = child;
			if(std::wstring(text) == L"Cancel / remove") controls.cancel = child;
			return TRUE;
		}, reinterpret_cast<LPARAM>(&controls));
		check(controls.list != nullptr, "Outbox dialog table was not found");
		check(ListView_GetItemCount(controls.list) == 2, "Outbox dialog did not show queued messages");
		ListView_SetItemState(controls.list, 0, LVIS_SELECTED, LVIS_SELECTED);
		check(controls.cancel && IsWindowEnabled(controls.cancel), "Outbox cancellation control was unavailable");
		SendMessage(controls.cancel, BM_CLICK, 0, 0);
		check(outbox->getStore().list().size() == 1 && ListView_GetItemCount(controls.list) == 1,
			"Outbox cancellation did not update durable state and the visible list");
		DestroyWindow(dialog.handle());
	}
	check(PrivateFrame::privateSendNotice(tabs, second, notice), "Deferred private offer could not open after a PM closed");
	PrivateFrame::closeAll(false);
	for(unsigned i = 0; i < 200; ++i)
		app.dispatch();
	DestroyWindow(tabs->handle());
}

void verifyTransferIcons(dwt::Window* window, dwt::Application& app, const std::string& directory) {
	ImageLists::fileImages = dwt::ImageListPtr(new dwt::ImageList(dwt::Point(16, 16)));
	for(auto resource : { IDI_DIRECTORY, IDI_DIRECTORY, IDI_FILE, IDI_USER, IDI_PRIVATE })
		ImageLists::fileImages->add(*IconManager::load(resource, 16));
	ImageLists::fileFlagOffset = CountryFlags::append(*ImageLists::fileImages);

	for(auto mode : { dwt::Appearance::Mode::Light, dwt::Appearance::Mode::Dark }) {
		app.getAppearance().configure(mode, dwt::Appearance::defaultPalette());
		auto view = new TransferView(window, nullptr);
		view->resize(dwt::Rectangle(0, 0, 1200, 200));
		const auto tables = view->getChildren<dwt::TableTree>();
		check(tables.first != tables.second, "TransferView table is missing");
		auto table = *tables.first;
		const auto& palette = app.getAppearance().getPalette();
		table->setColor(palette.text, palette.background);
		for(int column = 0; column < Header_GetItemCount(ListView_GetHeader(table->handle())); ++column)
			table->setColumnWidth(column, 60);
		table->setColumnWidth(2, 310);
		table->setColumnWidth(3, 160);
		table->setColumnWidth(4, 150);

		// Feed the real connection listener and timer, then inspect every native
		// subitem. A synthetic Row callback would miss TransferInfo's PM branch.
		auto waitRows = [&](int expected) {
			const auto deadline = GetTickCount64() + 5000;
			while(GetTickCount64() < deadline) {
				app.dispatch();
				if(expected > 1 && table->size() && table->getText(0, 3) == str(TF_("%1% users") % 2)) {
					LVITEM parent { LVIF_PARAM, 0 };
					check(ListView_GetItem(table->handle(), &parent) != FALSE, "Cannot retrieve transfer group");
					table->expand(parent.lParam);
				}
				if(static_cast<int>(table->size()) == expected)
					return;
				Sleep(1);
			}
			check(false, "TransferView did not process the connection event");
		};

		auto verifyRow = [&](int row, int expectedIcon) {
			const auto columns = Header_GetItemCount(ListView_GetHeader(table->handle()));
			for(int column = 0; column < columns; ++column) {
				LVITEM item { LVIF_IMAGE, row, column };
				check(ListView_GetItem(table->handle(), &item) != FALSE, "Cannot retrieve transfer subitem image");
				check(column == 0 ? item.iImage == expectedIcon : item.iImage < 0,
					"TransferView repeated a user icon outside the File column");
			}
		};

		HintedUser peer(UserPtr(new User(CID::generate())), "adcs://transfer-icons.invalid:411");
		ConnectionQueueItem first(peer, CONNECTION_TYPE_PM, "icon-test-first");
		ConnectionQueueItem second(peer, CONNECTION_TYPE_PM, "icon-test-second");
		ConnectionManager::getInstance()->fire(ConnectionManagerListener::Added(), &first);
		waitRows(1);
		verifyRow(0, ImageLists::TRANSFER_ICON_PM);

		ConnectionManager::getInstance()->fire(ConnectionManagerListener::Added(), &second);
		waitRows(3);
		LVITEM parent { LVIF_PARAM, 0 };
		check(ListView_GetItem(table->handle(), &parent) != FALSE, "Cannot retrieve expanded transfer group");
		for(int iteration = 0; iteration < 3; ++iteration) {
			verifyRow(0, ImageLists::TRANSFER_ICON_PM);
			verifyRow(1, ImageLists::TRANSFER_ICON_USER);
			verifyRow(2, ImageLists::TRANSFER_ICON_USER);
			table->collapse(parent.lParam);
			verifyRow(0, ImageLists::TRANSFER_ICON_PM);
			table->expand(parent.lParam);
		}

		snapshot(table->handle(), directory + (mode == dwt::Appearance::Mode::Dark ? "transfer-icons-dark.bmp" : "transfer-icons-light.bmp"));
		view->prepareClose();
		DestroyWindow(view->handle());
	}
}
}

int dwtMain(dwt::Application& app) {
	try {
		WSADATA sockets {};
		check(WSAStartup(MAKEWORD(2, 2), &sockets) == 0, "Cannot initialize HTTP test sockets");
		struct SocketCleanup { ~SocketCleanup() { WSACleanup(); } } socketCleanup;
		wchar_t cwd[32768];
		check(GetCurrentDirectoryW(std::size(cwd), cwd) != 0, "Cannot find test workspace");
		const auto directory = Text::fromT(cwd) + "\\build\\geolite2\\ui\\";
		Util::PathsMap paths;
		for(int path = 0; path < Util::PATH_LAST; ++path)
			paths[static_cast<Util::Paths>(path)] = directory;
		Util::initialize(paths);
		File::ensureDirectory(directory);
		ResourceManager::newInstance();
		SettingsManager::newInstance();
		LogManager::newInstance();
		TimerManager::newInstance();
		HashManager::newInstance();
		SearchManager::newInstance();
		ClientManager::newInstance();
		PluginManager::newInstance();
		CryptoManager::newInstance();
		ConnectionManager::newInstance();
		DirectTransferManager::newInstance();
		PrivateChatManager::newInstance();
		MessageOutboxManager::newInstance();
		MessageOutboxManager::getInstance()->getStore().open(":memory:");
		WindowManager::newInstance();
		UploadManager::newInstance();
		DownloadManager::newInstance();
		QueueManager::newInstance();
		ShareManager::newInstance();
		HttpManager::newInstance();
		FavoriteManager::newInstance();
		UserMatchManager::newInstance();
		GeoManager::newInstance();
		IconManager::initialize();
		for(const auto& input : { L"/stats", L"/stats preview", L"/stats invalid" }) {
			tstring command(input), param, message, status;
			bool thirdPerson = false;
			check(ChatCommands::checkCommand(command, param, message, status, thirdPerson), "Stats command was not handled");
			if(tstring(input) == L"/stats") {
				// The BDC++ layout: a header on a line of its own, then tab-separated labels and values.
				check(status.empty() && message.find(L"\n_[ ") == 0 && message.find(L" Client Information ]_\n |\n | Uptime\n |\tCLI\t") != tstring::npos,
					"Stats is not laid out like the BDC++ report");
				for(const auto* label : { L" |\tOS\t", L" |\tCPU\t", L" |\tCLK\t", L" |\tTHD\t", L" |\tRAM\t", L" |\tSTR\t", L" |\tRES\t",
					L" | Libs\n |\tZLib version: ", L" |\tOpenSSL version: ", L" |\tSQLite version: " })
					check(message.find(label) != tstring::npos, "Stats omits a line of the BDC++ report");
				File(directory + "system-stats.txt", File::WRITE, File::CREATE | File::TRUNCATE).write(Text::fromT(message));
			} else {
				check(message.empty() && !status.empty(), "Stats preview/invalid arguments sent a chat message");
			}
		}
		// Windows edition IDs are shown by the names people know; a long-term servicing edition says so, with its year
		// where the build tells it, and an ID that is not known stays as it is.
		check(SystemStats::windowsEditionName("IoTEnterpriseS", 26300) == "IoT Enterprise LTSC", "IoTEnterpriseS was not named IoT Enterprise LTSC");
		check(SystemStats::windowsEditionName("IoTEnterpriseS", 26100) == "IoT Enterprise LTSC 2024", "The 2024 LTSC release was not named");
		check(SystemStats::windowsEditionName("EnterpriseS", 19044) == "Enterprise LTSC 2021" &&
			SystemStats::windowsEditionName("EnterpriseS", 17763) == "Enterprise LTSC 2019" &&
			SystemStats::windowsEditionName("EnterpriseS", 14393) == "Enterprise LTSB 2016" &&
			SystemStats::windowsEditionName("EnterpriseSN", 19044) == "Enterprise N LTSC 2021", "A long-term servicing release was not named");
		check(SystemStats::windowsEditionName("Professional", 26100) == "Pro" && SystemStats::windowsEditionName("Core", 19045) == "Home" &&
			SystemStats::windowsEditionName("ProfessionalWorkstation", 26100) == "Pro for Workstations" &&
			SystemStats::windowsEditionName("Enterprise", 26100) == "Enterprise" && SystemStats::windowsEditionName("IoTEnterprise", 26100) == "IoT Enterprise" &&
			SystemStats::windowsEditionName("ServerDatacenter", 20348) == "Datacenter", "An edition was not given its usual name");
		check(SystemStats::windowsEditionName("iotenterprises", 26300) == "IoT Enterprise LTSC", "Edition IDs are not matched without regard to case");
		check(SystemStats::windowsEditionName("SomethingNew", 26100) == "SomethingNew" && SystemStats::windowsEditionName("", 26100).empty(),
			"An unknown or missing edition was changed");
		// A long-term servicing edition never shows its raw ID, whatever this computer runs.
		check(SystemStats::collect().single.at("os").find("EnterpriseS") == std::string::npos, "The OS line shows a raw edition ID");

		// Every report, in plain text and as RTF0, with the short names BDC++ had.
		for(const auto* name : { L"stats", L"sysinfo", L"si", L"netstat", L"ns", L"diskinfo", L"di", L"diskfree", L"df", L"uptime", L"ut",
			L"osinfo", L"os", L"cinfo", L"ci", L"libs" }) {
			for(const bool rich : { false, true }) {
				tstring command = tstring(L"/") + name + (rich ? L" rtf" : L""), param, message, status;
				bool thirdPerson = false, richText = false;
				check(ChatCommands::checkCommand(command, param, message, status, thirdPerson, richText), "Report command was not handled");
				check(!message.empty() && status.empty() && richText == rich && !thirdPerson, "Report command did not produce a message");
				check(message.find(L"%[") == tstring::npos, "A report left a name unexpanded");
				File(directory + "report-" + Text::fromT(name) + (rich ? "-rich" : "") + ".txt", File::WRITE, File::CREATE | File::TRUNCATE).write(Text::fromT(message));
				if(rich) {
					auto markdown = Text::fromT(message);
					check(RichText::prepareOutgoingMessage(markdown, true, "adc://hub.example:411"), "A rich report cannot be sent as RTF0");
				}
				tstring previewCommand = tstring(L"/") + name + (rich ? L" rtf preview" : L" preview"), previewParam, previewMessage, previewStatus;
				bool previewThirdPerson = false, previewRich = false;
				check(ChatCommands::checkCommand(previewCommand, previewParam, previewMessage, previewStatus, previewThirdPerson, previewRich) &&
					previewMessage.empty() && !previewStatus.empty() && !previewRich, "A report preview was sent or empty");
			}
		}
		for(const auto* input : { L"/stats edit rtf", L"/netstat edit", L"/uptime reset", L"/stats reset preview", L"/stats edit reset", L"/uptime frobnicate" }) {
			tstring command(input), param, message, status;
			bool thirdPerson = false, richText = false;
			check(ChatCommands::checkCommand(command, param, message, status, thirdPerson, richText) && message.empty() && !richText &&
				status.find(L"Usage: /stats") == 0, "An invalid report argument was not refused");
		}
		{
			tstring command = L"/stats rtf", param, message, status;
			bool thirdPerson = false;
			check(ChatCommands::checkCommand(command, param, message, status, thirdPerson) && message.empty() && !status.empty(),
				"A caller that cannot send RTF0 was handed a rich report");
		}
		{
			// The user's layout file: /stats reset writes the built-in layouts, an edited section replaces one report
			// and the others keep theirs, a reset keeps the edit as .bak, and a broken file never stops a report.
			const auto layout = directory + "StatsTemplates.txt";
			File::deleteFile(layout);
			File::deleteFile(layout + ".bak");
			auto run = [](const wchar_t* input, tstring& message, tstring& status, bool& richText) {
				tstring command(input), param;
				bool thirdPerson = false;
				message.clear();
				status.clear();
				richText = false;
				check(ChatCommands::checkCommand(command, param, message, status, thirdPerson, richText), "Report command was not handled");
			};
			auto write = [&](const std::string& text) {
				File(layout, File::WRITE, File::CREATE | File::TRUNCATE).write(text);
			};
			tstring message, status;
			bool richText = false;

			run(L"/stats reset", message, status, richText);
			check(message.empty() && status.find(L"reset") != tstring::npos && File::getSize(layout) > 1000, "/stats reset did not write the layouts");
			run(L"/uptime", message, status, richText);
			check(message.find(L" Uptime\n |\tCLI\t") != tstring::npos && status.empty(), "The written layouts changed the uptime report");

			write("preamble\n[uptime]\nMine: %[version] %[drive.path]\n[uptime-rich]\n**Mine** %[version]\n");
			run(L"/uptime", message, status, richText);
			// "%[drive.path]" makes the line repeat for every drive: "Mine: 0.8842-RC4 C:\" and so on.
			check(message.find(L"Mine: ") == 0 && message.find(L"%[") == tstring::npos && message.find(L":\\") != tstring::npos && !richText &&
				message.find(L"CLI") == tstring::npos, "An edited section was not used");
			run(L"/uptime rtf", message, status, richText);
			check(message.find(L"**Mine** ") == 0 && richText, "An edited rich section was not used");
			run(L"/netstat", message, status, richText);
			check(message.find(L"\n_[ ") == 0 && message.find(L"Network Statistics") != tstring::npos, "A report without a section lost its built-in layout");

			run(L"/stats reset", message, status, richText);
			check(File(layout + ".bak", File::READ, File::OPEN).read().find("Mine:") != std::string::npos, "A reset did not keep the edited file");
			run(L"/uptime", message, status, richText);
			check(message.find(L"Mine") == tstring::npos, "A reset did not restore the built-in layout");

			write("[uptime]\n\xff\xfe not utf-8\n");
			run(L"/uptime", message, status, richText);
			check(message.find(L" Uptime\n |\tCLI\t") != tstring::npos && status.find(L"UTF-8") != tstring::npos, "A broken layout file stopped the report");
			run(L"/uptime preview", message, status, richText);
			check(message.empty() && status.find(L"UTF-8") != tstring::npos && status.find(L"CLI") != tstring::npos, "A preview did not show the layout warning with the report");

			write("[uptime]\n\n[netstat]\nx\n");
			run(L"/uptime", message, status, richText);
			check(message.empty() && status.find(L"[uptime]") != tstring::npos, "An empty section was sent or not explained");
			File::deleteFile(layout);
			File::deleteFile(layout + ".bak");
		}
		SettingsManager::getInstance()->set(SettingsManager::ICON_PACK, IconManager::EMBEDDED_PACK);
		check(GeoIPUpdate::validHostedUrl("https://github.com/example/data/releases/latest/download/GeoLite2-Country.mmdb"),
			"GitHub release URL was rejected");
		check(!GeoIPUpdate::validHostedUrl("http://example.test/data.mmdb") &&
				!GeoIPUpdate::validHostedUrl("https://user:secret@example.test/data.mmdb") &&
				!GeoIPUpdate::validHostedUrl("https://example.test/\r\nAuthorization: secret"),
			"Unsafe hosted URL was accepted");
		UiServices::initFont();
		ControlSeeds::init();
		const std::string key = "synthetic-test-key-not-a-MaxMind-credential";
		const auto encrypted = GeoIPUpdate::protectKey(key);
		check(encrypted != key && encrypted.find(key) == std::string::npos, "License key was not protected");
		check(GeoIPUpdate::unprotectKey(encrypted) == key, "License key did not round-trip through Windows protection");
		check(GeoIPUpdate::unprotectKey("invalid").empty(), "Invalid protected key was accepted");
		check(GeoIPUpdate::protectKey("").empty(), "Clearing a key did not clear storage");
		SettingsManager::getInstance()->set(SettingsManager::ICON_PACK, Text::fromT(cwd) + "\\test\\dcpp\\data\\geoip\\flag-override.dcico");
		IconManager::reload();
		check(IconManager::load(IDI_FLAG_GB, 16) != nullptr, "Flag package override failed");
		check(IconManager::load(IDI_FLAG_JP, 16) != nullptr, "Broken flag override did not fall back");
		const auto packState = IconManager::getRuntimeInfo();
		check(packState.cachedPackageIcons == 1 && packState.cachedEmbeddedIcons == 1,
			"Flag package selection/fallback did not use the expected sources");
		SettingsManager::getInstance()->set(SettingsManager::ICON_PACK, IconManager::EMBEDDED_PACK);
		IconManager::reload();
		auto window = new dwt::Window();
		dwt::Window::Seed seed;
		seed.caption = L"GeoLite2 flag test";
		seed.location = dwt::Rectangle(-32000, -32000, 620, 240);
		window->create(seed);
		verifyPrivateSendIndicator(window, app);
		verifyPrivateSendPM(window, app);
		verifyTransferIcons(window, app, directory);
		for(auto mode : { dwt::Appearance::Mode::Light, dwt::Appearance::Mode::Dark }) {
			app.getAppearance().configure(mode, dwt::Appearance::defaultPalette());
			for(int size : { 16, 24, 32, 48 }) {
				auto images = dwt::ImageListPtr(new dwt::ImageList(dwt::Point(size, size)));
				const auto first = CountryFlags::append(*images);
				const auto gb = CountryFlags::index("GB", first), jp = CountryFlags::index("JP", first);
				check(gb >= 0 && jp >= 0 && gb != jp, "Country resource mapping failed");
				check(CountryFlags::index("", first) == -1 && CountryFlags::index("ZZ", first) == -1, "Unknown countries received a flag");
				Row parent { { L"Peer", L"81.2.69.160" }, gb }, child { { L"Peer IPv6", L"2001:218::" }, jp };
				using Tree = TypedTable<Row, false, dwt::TableTree>;
				auto table = window->addChild(Tree::Seed(dwt::Table::Seed()));
				table->resize(dwt::Rectangle(0, 0, 600, 200));
				table->addColumn(L"Peer", 180);
				table->addColumn(L"IP", 380);
				table->setSmallImageList(images);
				table->setImageColumns({ 1 });
				table->insert(&parent);
				verify(table, 0, gb);
				table->insertChild(reinterpret_cast<LPARAM>(&parent), reinterpret_cast<LPARAM>(&child));
				for(int iteration = 0; iteration < 3; ++iteration) {
					table->expand(reinterpret_cast<LPARAM>(&parent));
					check(table->size() == 2, "Tree child did not expand");
					verify(table, 1, jp);
					check(table->getText(1, 0) == child.text[0], "Flag callbacks erased the grouped peer name");
					table->collapse(reinterpret_cast<LPARAM>(&parent));
					verify(table, 0, gb);
				}

				if(size == 16 || size == 32) {
					table->expand(reinterpret_cast<LPARAM>(&parent));
					snapshot(table->handle(),
						directory + (mode == dwt::Appearance::Mode::Dark ? "flags-dark-" : "flags-light-") + std::to_string(size) + ".bmp");
				}

				DestroyWindow(table->handle());
			}
		}

		auto appearance = new AppearancePage(window);
		check(!findCaption(appearance->handle(), L"Show borders around themed dialogs"), "Dialog borders still appear on Appearance");
		appearance->resize(dwt::Rectangle(0, 0, 620, 620));
		appearance->layout();
		snapshot(appearance->handle(), directory + "appearance-dark.bmp");
		DestroyWindow(appearance->handle());
		for(auto mode : { dwt::Appearance::Mode::Light, dwt::Appearance::Mode::Dark }) {
			app.getAppearance().configure(mode, dwt::Appearance::defaultPalette());
			uint8_t id[CID::SIZE] {};
			id[0] = 123;
			PrivateSendDlg privateDialog(window, HintedUser(UserPtr(new User(CID(id))), "adcs://private-test.invalid:411"));
			privateDialog.create(dwt::ModalDialog::Seed(dwt::Point(740, 0)));
			privateDialog.resize(dwt::Rectangle(dwt::Point(-32000, -32000), privateDialog.getWindowRect().size));
			privateDialog.setVisible(true);
			for(unsigned i = 0; i < 200; ++i)
				app.dispatch();
			bool visibleReadiness = false;
			EnumChildWindows(privateDialog.handle(), [](HWND child, LPARAM value) -> BOOL {
				wchar_t text[512] {};
				GetWindowTextW(child, text, std::size(text));
				if(std::wstring(text).find(L"Private Send is disabled.") != std::wstring::npos)
					*reinterpret_cast<bool*>(value) = IsWindowVisible(child) != FALSE;
				return TRUE;
			}, reinterpret_cast<LPARAM>(&visibleReadiness));
			check(visibleReadiness, "Empty Private Send queue does not explain why sending is unavailable");
			const auto clear = findCaption(privateDialog.handle(), L"C&lear list");
			const auto addContact = findCaption(privateDialog.handle(), L"&Add contact");
			check(addContact && IsWindowVisible(addContact), "Add contact is hidden behind Details");
			check(clear && IsWindowVisible(clear), "Private Send clear-list button is missing");
			check(!IsWindowEnabled(clear), "Empty private-send list enables clearing");
			bool testingNotice = false;
			EnumChildWindows(privateDialog.handle(), [](HWND child, LPARAM value) -> BOOL {
				wchar_t text[512] {};
				GetWindowTextW(child, text, std::size(text));
				if(std::wstring(text).find(L"Testing mode: contact verification is disabled.") == 0)
					*reinterpret_cast<bool*>(value) = IsWindowVisible(child) != FALSE;
				return TRUE;
			}, reinterpret_cast<LPARAM>(&testingNotice));
			check(testingNotice, "Private Send does not identify the unverified testing mode");
			bool statsColumns = false;
			EnumChildWindows(privateDialog.handle(), [](HWND child, LPARAM value) -> BOOL {
				if(dynamic_cast<dwt::Table*>(dwt::hwnd_cast<dwt::Widget*>(child))) {
					const auto header = ListView_GetHeader(child);
					check(Header_GetItemCount(header) == 3, "Private Send should have three compact columns");
					const wchar_t* expected[] = { L"File", L"Status", L"Progress" };
					for(int i = 0; i < 3; ++i) {
						wchar_t text[128] {};
						HDITEM item {};
						item.mask = HDI_TEXT;
						item.pszText = text;
						item.cchTextMax = std::size(text);
						check(Header_GetItem(header, i, &item) && std::wstring(text) == expected[i],
							"Private Send statistics column has the wrong heading");
					}
					RECT last {}, client {};
					Header_GetItemRect(header, 2, &last);
					GetClientRect(child, &client);
					check(last.right <= client.right, "Private Send statistics require horizontal scrolling");
					*reinterpret_cast<bool*>(value) = true;
				}
				return TRUE;
			}, reinterpret_cast<LPARAM>(&statsColumns));
			check(statsColumns, "Private Send transfer table is missing");
			HWND detailsButton = nullptr;
			EnumChildWindows(privateDialog.handle(), [](HWND child, LPARAM value) -> BOOL {
				wchar_t text[128] {};
				GetWindowTextW(child, text, std::size(text));
				if(std::wstring(text) == L"&Details >>")
					*reinterpret_cast<HWND*>(value) = child;
				if(std::wstring(text) == L"&Send file...")
					check(!IsWindowEnabled(child), "Unavailable Private Send button is enabled");
				if(std::wstring(text) == L"&Pause" || std::wstring(text) == L"&Cancel transfer")
					check(!IsWindowVisible(child), "Empty queue exposes transfer actions");
				if(std::wstring(text) == L"&Verify contact...")
					check(!IsWindowVisible(child), "Contact details should start collapsed");
				return TRUE;
			}, reinterpret_cast<LPARAM>(&detailsButton));
			check(detailsButton != nullptr, "Private Send details button is missing");
			const auto compactHeight = privateDialog.getWindowRect().size.y;
			SendMessage(detailsButton, BM_CLICK, 0, 0);
			check(privateDialog.getWindowRect().size.y > compactHeight, "Details did not expand the dialog");
			snapshot(privateDialog.handle(),
				directory + (mode == dwt::Appearance::Mode::Dark ? "private-send-details-dark.bmp" : "private-send-details-light.bmp"), true);
			SendMessage(detailsButton, BM_CLICK, 0, 0);
			check(privateDialog.getWindowRect().size.y == compactHeight, "Collapsing details changed the compact layout");

			bool visibleFooter = false;
			EnumChildWindows(
				privateDialog.handle(),
				[](HWND child, LPARAM value) -> BOOL {
					wchar_t text[512] {};
					GetWindowTextW(child, text, std::size(text));
					if(std::wstring(text).find(L"Default download folder:") == 0) {
						check(std::wstring(text).find(Text::toT(SETTING(DOWNLOAD_DIRECTORY))) != std::wstring::npos,
							"Private Send footer does not show the configured download folder");
						const auto dialog = GetAncestor(child, GA_ROOT);
						RECT row {}, client {};
						GetWindowRect(child, &row);
						MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&row), 2);
						GetClientRect(dialog, &client);
						*reinterpret_cast<bool*>(value) = row.top >= 0 && row.bottom <= client.bottom;
					}

					return TRUE;
				},
				reinterpret_cast<LPARAM>(&visibleFooter));
			check(visibleFooter, "Private Send footer is clipped by caption metrics");
			snapshot(privateDialog.handle(),
				directory + (mode == dwt::Appearance::Mode::Dark ? "private-send-dark.bmp" : "private-send-light.bmp"), true);
			DestroyWindow(privateDialog.handle());
		}

		auto experimentalTabs = window->addChild(dwt::TabView::Seed());
		experimentalTabs->resize(dwt::Rectangle(0, 0, 620, 1400));
		ExperimentalFrame::openWindow(experimentalTabs);
		auto experimental = ExperimentalFrame::frame;
		check(experimental != nullptr, "The Experimental window did not open");
		for(unsigned i = 0; i < 200; ++i)
			app.dispatch();
		snapshot(experimental->handle(), directory + "sharing-dark.bmp");
		// The dialog border option is on the Themes tab; a hidden check box ignores BM_CLICK.
		experimental->tabs->setActive(experimental->pages[ExperimentalFrame::PAGE_THEMES]);
		experimental->layout();
		auto borders = findCaption(experimental->handle(), L"Show borders around themed dialogs");
		check(borders != nullptr, "Dialog borders are missing from the Experimental window");
		SendMessage(borders, BM_CLICK, 0, 0);
		check(!app.getAppearance().getDialogBorders(), "The dialog border option did not apply at once");
		experimental->tabs->setActive(experimental->pages[ExperimentalFrame::PAGE_OTHER]);
		experimental->layout();
		HWND password = nullptr;
		auto setLimit = [&](const wchar_t* caption, const wchar_t* value) {
			auto label = findCaption(experimental->handle(), caption);
			check(label != nullptr, "Offline message limit setting is missing");
			auto edit = GetWindow(label, GW_HWNDNEXT);
			check(dwt::hwnd_cast<dwt::TextBox*>(edit) != nullptr, "Offline message limit field is missing");
			SetWindowTextW(edit, value);
			// Enter applies a field without waiting for typing to pause.
			SendMessage(edit, WM_KEYDOWN, VK_RETURN, 0);
		};
		setLimit(L"Maximum retained messages", L"123");
		setLimit(L"Maximum message size", L"32");
		setLimit(L"Pending messages expire after", L"14");
		EnumChildWindows(
			experimental->handle(),
			[](HWND child, LPARAM data) -> BOOL {
				if(dynamic_cast<dwt::TextBox*>(dwt::hwnd_cast<dwt::Widget*>(child)) && SendMessage(child, EM_GETPASSWORDCHAR, 0, 0))
					*reinterpret_cast<HWND*>(data) = child;
				return TRUE;
			},
			reinterpret_cast<LPARAM>(&password));
		check(password != nullptr, "MaxMind license key field is missing or unmasked");
		RECT bounds, client;
		GetWindowRect(password, &bounds);
		MapWindowPoints(nullptr, experimental->handle(), reinterpret_cast<POINT*>(&bounds), 2);
		GetClientRect(experimental->handle(), &client);
		check(bounds.left >= 0 && bounds.right <= client.right && bounds.top >= 0 && bounds.bottom <= client.bottom &&
				bounds.right > bounds.left,
			"MaxMind key field is clipped");
		SetWindowTextW(password, Text::toT(key).c_str());
		SendMessage(password, WM_KEYDOWN, VK_RETURN, 0);
		check(SETTING(OUTBOX_MAX_ENTRIES) == 123 && SETTING(OUTBOX_MAX_MESSAGE_BYTES) == 32 * 1024 &&
			SETTING(OUTBOX_EXPIRY_DAYS) == 14, "Offline message settings were not applied in the expected units");
		auto& outboxStore = MessageOutboxManager::getInstance()->getStore();
		MessageOutbox::Entry queued;
		queued.cid = CID::generate().toBase32(); queued.nick = "Settings test";
		queued.hub = "adcs://settings-test.invalid"; queued.text = string(32 * 1024, 'x');
		outboxStore.enqueue(queued, 100);
		check(outboxStore.list().back().expires == 100 + 14 * 86400, "Applied limits did not reach the running outbox");
		check(!SETTING(THEMED_DIALOG_BORDERS), "The dialog border preference did not apply from the Experimental window");
		check(GeoIPUpdate::unprotectKey(SETTING(MAXMIND_LICENSE_KEY)) == key, "The Experimental window did not protect the license key");
		snapshot(experimental->handle(), directory + "settings-dark.bmp");
		experimental->tabs->setActive(experimental->pages.front());
		for(int width : { 580, 780, 620 }) {
			experimentalTabs->resize(dwt::Rectangle(0, 0, width, 1400));
			experimental->layout();
		}

		for(unsigned i = 0; i < 200; ++i)
			app.dispatch();
		snapshot(experimental->handle(), directory + "sharing-dark-resized.bmp");
		// The window closes from an asynchronous call, which runs once the message queue is empty.
		experimental->close(true);
		// Sleep only when the queue is empty: timers keep it from ever being empty right after a sleep.
		for(auto end = GetTickCount64() + 4000; ExperimentalFrame::frame && GetTickCount64() < end; ) {
			if(!app.dispatch()) Sleep(5);
		}
		check(!ExperimentalFrame::frame, "The Experimental window did not close");
		check(!app.getAppearance().getDialogBorders() && !SETTING(THEMED_DIALOG_BORDERS),
			"Closing the Experimental window changed the dialog border preference");
		DestroyWindow(window->handle());

		// Optional live check against a public synthetic fixture, never user settings.
		wchar_t testUrl[8192] {};
		if(GetEnvironmentVariableW(L"DCPLUSPLUS_GEOIP_TEST_URL", testUrl, std::size(testUrl))) {
			SettingsManager::getInstance()->set(SettingsManager::GEOIP_DOWNLOAD_URL, Text::fromT(testUrl));
			SettingsManager::getInstance()->set(SettingsManager::GEOIP_USE_MAXMIND, false);
			TransferEvents events;
			HttpManager::getInstance()->addListener(&events);
			GeoIPUpdate updater;
			updater.startUpdate(true);
			bool installed = false;
			for(unsigned i = 0; i < 450 && !installed && !events.failed; ++i) {
				Sleep(100);
				installed = updater.poll();
			}

			updater.stop();
			HttpManager::getInstance()->removeListener(&events);
			check(installed && events.added == 1 && events.bytes > 0 && events.completed == 1 && events.failed == 0,
				"Live hosted fixture download/HttpManager lifecycle failed");
			check(GeoManager::getInstance()->lookup("81.2.69.160").code == "GB", "Downloaded fixture failed lookup");
			std::puts("Live hosted MMDB installed with HttpManager progress and completion events.");
		}

		GeoManager::getInstance()->close();
		GeoManager::deleteInstance();
		WindowManager::deleteInstance();
		UserMatchManager::deleteInstance();
		PrivateChatManager::deleteInstance();
		MessageOutboxManager::deleteInstance();
		DirectTransferManager::deleteInstance();
		ConnectionManager::deleteInstance();
		CryptoManager::deleteInstance();
		ShareManager::deleteInstance();
		FavoriteManager::getInstance()->shutdown();
		FavoriteManager::deleteInstance();
		HttpManager::getInstance()->shutdown();
		HttpManager::deleteInstance();
		QueueManager::deleteInstance();
		UploadManager::deleteInstance();
		DownloadManager::deleteInstance();
		ClientManager::deleteInstance();
		PluginManager::deleteInstance();
		SearchManager::deleteInstance();
		HashManager::getInstance()->shutdown();
		HashManager::deleteInstance();
		TimerManager::getInstance()->shutdown();
		TimerManager::deleteInstance();
		LogManager::deleteInstance();
		SettingsManager::deleteInstance();
		ResourceManager::deleteInstance();
		std::puts("GeoIP credentials, country flags, and TransferView icons across all columns and tree expansion passed.");

		return 0;
	} catch(const std::exception& e) {
		std::fprintf(stderr, "%s\n", e.what());

		return 1;
	}
}
