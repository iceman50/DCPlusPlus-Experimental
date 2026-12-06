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

#ifndef DCPLUSPLUS_WIN32_WEB_SERVER_TAB_H
#define DCPLUSPLUS_WIN32_WEB_SERVER_TAB_H

#include <win32/frames/experimental/ExperimentalTabs.h>

/**
 * The web server that lets a browser or an app that speaks the AirDC++ web API control this client: the
 * switch, the ports, who may connect, the accounts that can log in, and what the server is doing now.
 * The server's own settings live in web-server.json and the accounts in web-users.json (not in
 * DCPlusPlus.xml), so they are changed here through the web server manager.
 */
class WebServerTab : public ExperimentalTab {
public:
	WebServerTab(TabViewPtr parent, LiveSettings& live);

	void refresh() override;

private:
	void build() override;

	void handleEnabled();
	void handleOpen();
	void handleAllowOthers();
	/** Make the server follow the settings: start, stop or restart, without waiting for it. */
	void applyServerState();
	/** Write the web server's settings and accounts. */
	void saveWebFiles();
	bool writePort(bool tls, const tstring& text);
	void updateStatus();
	void updateAccounts();

	void handleAddAccount();
	void handleChangePassword();
	void handleRemoveAccount();
	/** The user chosen in the account list, "" when there is none. */
	string selectedAccount() const;
	void showError(const tstring& message);

	CheckBoxPtr enabled;
	TextBoxPtr httpPort;
	TextBoxPtr tlsPort;
	CheckBoxPtr allowOthers;
	LabelPtr status;
	LabelPtr fingerprint;
	ButtonPtr open;
	ComboBoxPtr accounts;
	ButtonPtr changePassword;
	ButtonPtr removeAccount;
	/** The accounts as listed, to list them again only when they changed. */
	std::vector<string> listedAccounts;
	bool loading = false;
	/** The status last shown, so that the timer changes the label only when it differs. */
	tstring shownStatus;
};

#endif // !defined(DCPLUSPLUS_WIN32_WEB_SERVER_TAB_H)
