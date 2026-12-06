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
#include <win32/frames/experimental/WebServerTab.h>

#include <algorithm>

#include <dcpp/settings/SettingsManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/WebUser.h>

#include <dwt/widgets/Button.h>
#include <dwt/widgets/CheckBox.h>
#include <dwt/widgets/ComboBox.h>
#include <dwt/widgets/Grid.h>
#include <dwt/widgets/GroupBox.h>
#include <dwt/widgets/Label.h>
#include <dwt/widgets/MessageBox.h>
#include <dwt/widgets/TextBox.h>

#include <win32/dialog/ParamDlg.h>
#include <win32/resource.h>
#include <win32/settings/base/LiveSettings.h>
#include <win32/util/ControlSeeds.h>
#include <win32/util/ShellActions.h>

using dwt::Grid;
using dwt::GridInfo;
using dwt::Label;
using dwt::Button;
using dwt::CheckBox;

using dcpp::web::WebServerManager;
using dcpp::web::WebServerSettings;
using dcpp::web::WebUser;

namespace {

/** The shortest password this window accepts for an account (the web API itself takes any). */
constexpr size_t minPasswordLength = 8;
/** Where the server listens when it accepts other devices. */
const char* const anyAddress = "0.0.0.0";

WebServerManager* manager() {
	return WebServerManager::getInstance();
}

}

WebServerTab::WebServerTab(TabViewPtr parent, LiveSettings& live) :
	ExperimentalTab(parent, T_("Web server"), IDH_EXPERIMENTALPAGE, live)
{
}

void WebServerTab::build() {
	auto* web = manager();
	auto& settings = web->getSettings();

	{
		auto group = addGroup(LEFT, T_("Web server"), IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ENABLED);
		auto cur = group->addChild(Grid::Seed(7, 1));
		cur->column(0).mode = GridInfo::FILL;

		enabled = cur->addChild(CheckBox::Seed(T_("Run the web server (web interface and apps that use the AirDC++ web API)")));
		enabled->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ENABLED);
		enabled->setChecked(SETTING(WEB_SERVER_ENABLED));
		enabled->onClicked([this] { handleEnabled(); });

		auto ports = cur->addChild(Grid::Seed(2, 3));
		ports->column(1).size = 72;
		ports->column(1).mode = GridInfo::STATIC;
		ports->column(2).mode = GridInfo::FILL;
		ports->row(0).align = GridInfo::CENTER;
		ports->row(1).align = GridInfo::CENTER;
		ports->setSpacing(6);

		ports->addChild(Label::Seed(T_("HTTPS port")))->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_PORTS);
		tlsPort = ports->addChild(ControlSeeds::Dialog::textBox);
		tlsPort->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_PORTS);
		tlsPort->setAccessibleName(T_("Web server HTTPS port"));
		live.addText(tlsPort, SettingsManager::WEB_SERVER_ENABLED, [&settings] {
			return Text::toT(std::to_string(settings.get(WebServerSettings::TLS_PORT).num()));
		}, [this](const tstring& text) { return writePort(true, text); });
		ports->addChild(Label::Seed(T_("0 turns this port off")));

		ports->addChild(Label::Seed(T_("HTTP port")))->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_PORTS);
		httpPort = ports->addChild(ControlSeeds::Dialog::textBox);
		httpPort->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_PORTS);
		httpPort->setAccessibleName(T_("Web server HTTP port"));
		live.addText(httpPort, SettingsManager::WEB_SERVER_ENABLED, [&settings] {
			return Text::toT(std::to_string(settings.get(WebServerSettings::PLAIN_PORT).num()));
		}, [this](const tstring& text) { return writePort(false, text); });
		ports->addChild(Label::Seed(T_("Only for this computer; sends passwords unprotected")));

		allowOthers = cur->addChild(CheckBox::Seed(T_("Let other devices on the network connect (HTTPS port only)")));
		allowOthers->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ALLOW_OTHERS);
		allowOthers->setChecked(settings.get(WebServerSettings::TLS_BIND).str() != "localhost" &&
			settings.get(WebServerSettings::TLS_BIND).str() != "127.0.0.1");
		allowOthers->onClicked([this] { handleAllowOthers(); });

		cur->addChild(Label::Seed(T_("A phone or another computer opens https://<this computer's address>:<HTTPS port>/ and\r\n"
			"accepts the certificate warning once: the certificate is made by DC++ and not signed by an authority.")))
			->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ALLOW_OTHERS);

		status = cur->addChild(Label::Seed(_T(" ")));
		status->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ENABLED);
		fingerprint = cur->addChild(Label::Seed(_T(" ")));
		fingerprint->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ENABLED);

		auto row = cur->addChild(Grid::Seed(1, 2));
		row->column(1).mode = GridInfo::FILL;
		open = row->addChild(Button::Seed(T_("&Open in the browser")));
		open->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ENABLED);
		open->onClicked([this] { handleOpen(); });
	}

	{
		auto group = addGroup(RIGHT, T_("Accounts"), IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ACCOUNTS);
		auto cur = group->addChild(Grid::Seed(4, 1));
		cur->column(0).mode = GridInfo::FILL;

		cur->addChild(Label::Seed(T_("Only these accounts can log in to the web server. Accounts with fewer rights than an\r\n"
			"administrator are made in the web interface, under Settings > Web users.")))
			->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ACCOUNTS);

		accounts = cur->addChild(ControlSeeds::Dialog::comboBox);
		accounts->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ACCOUNTS);
		accounts->setAccessibleName(T_("Web server accounts"));

		auto row = cur->addChild(Grid::Seed(1, 3));
		row->setSpacing(6);
		auto add = row->addChild(Button::Seed(T_("&Add administrator...")));
		add->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ACCOUNTS);
		add->onClicked([this] { handleAddAccount(); });
		changePassword = row->addChild(Button::Seed(T_("&Change password...")));
		changePassword->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ACCOUNTS);
		changePassword->onClicked([this] { handleChangePassword(); });
		removeAccount = row->addChild(Button::Seed(T_("&Remove...")));
		removeAccount->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ACCOUNTS);
		removeAccount->onClicked([this] { handleRemoveAccount(); });

		cur->addChild(Label::Seed(T_("The server starts only when there is an administrator account.")))
			->setHelpId(IDH_SETTINGS_EXPERIMENTAL_WEB_SERVER_ACCOUNTS);
	}

	updateAccounts();
	updateStatus();
	setTimer([this] { updateStatus(); return true; }, 1000);
}

void WebServerTab::refresh() {
	if(!enabled) {
		return;
	}

	loading = true;
	enabled->setChecked(SETTING(WEB_SERVER_ENABLED));
	loading = false;
	live.reload();
	updateAccounts();
	updateStatus();
}

void WebServerTab::showError(const tstring& message) {
	dwt::MessageBox(this).show(message, T_("Web server"), dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONEXCLAMATION);
}

void WebServerTab::saveWebFiles() {
	manager()->save();
}

void WebServerTab::applyServerState() {
	manager()->applyAsync(SETTING(WEB_SERVER_ENABLED));
}

void WebServerTab::handleEnabled() {
	if(loading) {
		return;
	}

	const bool on = enabled->getChecked();
	if(on && !manager()->getUserManager().hasUsers()) {
		// Nobody could log in, so ask for the first account now.
		handleAddAccount();
		if(!manager()->getUserManager().hasUsers()) {
			enabled->setChecked(false);
			return;
		}
	}

	SettingsManager::getInstance()->set(SettingsManager::WEB_SERVER_ENABLED, on);
	live.notify(SettingsManager::WEB_SERVER_ENABLED);
	applyServerState();
	updateStatus();
}

void WebServerTab::handleAllowOthers() {
	auto& settings = manager()->getSettings();
	settings.setValue(settings.get(WebServerSettings::TLS_BIND), allowOthers->getChecked() ? anyAddress : "localhost");
	saveWebFiles();
	if(SETTING(WEB_SERVER_ENABLED)) {
		applyServerState();
	}
}

bool WebServerTab::writePort(bool tls, const tstring& text) {
	auto value = Text::fromT(text);
	Util::trim(value);
	auto& settings = manager()->getSettings();
	auto& item = settings.get(tls ? WebServerSettings::TLS_PORT : WebServerSettings::PLAIN_PORT);
	const auto port = std::clamp(Util::toInt(value), 0, 65535);
	if(item.num() == port) {
		return false;
	}

	settings.setValue(item, port);
	saveWebFiles();
	if(SETTING(WEB_SERVER_ENABLED)) {
		applyServerState();
	}
	return true;
}

void WebServerTab::updateStatus() {
	if(!status) {
		return;
	}

	auto* web = manager();
	tstring text;
	tstring print;
	const bool running = web->isRunning();
	if(running) {
		const auto tlsPortNow = web->getTlsPort();
		const auto plainPortNow = web->getPlainPort();
		text = T_("Running");
		if(!tlsPortNow.empty()) {
			text += T_(": HTTPS on port ") + Text::toT(tlsPortNow);
		}
		if(!plainPortNow.empty()) {
			text += (tlsPortNow.empty() ? T_(": HTTP on port ") : T_(", HTTP on port ")) + Text::toT(plainPortNow);
		}
		const auto sha = web->getTlsFingerprint();
		if(!sha.empty()) {
			print = T_("Certificate fingerprint (SHA-256): ") + Text::toT(sha);
		}
	} else if(SETTING(WEB_SERVER_ENABLED)) {
		text = T_("Starting, or not running: see the System Log for the reason.");
	} else {
		text = T_("Not running.");
	}

	if(text + print != shownStatus) {
		shownStatus = text + print;
		status->setText(text);
		fingerprint->setText(print.empty() ? tstring(_T(" ")) : print);
	}

	open->setEnabled(running);
}

void WebServerTab::handleOpen() {
	auto* web = manager();
	if(!web->getTlsPort().empty()) {
		ShellActions::openLink(_T("https://localhost:") + Text::toT(web->getTlsPort()) + _T("/"));
	} else if(!web->getPlainPort().empty()) {
		ShellActions::openLink(_T("http://localhost:") + Text::toT(web->getPlainPort()) + _T("/"));
	}
}

string WebServerTab::selectedAccount() const {
	const auto index = accounts->getSelected();
	if(index < 0 || static_cast<size_t>(index) >= listedAccounts.size()) {
		return string();
	}
	return listedAccounts[static_cast<size_t>(index)];
}

void WebServerTab::updateAccounts() {
	if(!accounts) {
		return;
	}

	std::vector<string> names;
	for(const auto& u: manager()->getUserManager().getUsers()) {
		names.push_back(u->getUserName());
	}
	std::sort(names.begin(), names.end());

	const auto previous = selectedAccount();
	if(names != listedAccounts) {
		listedAccounts = names;
		accounts->clear();
		for(const auto& name: names) {
			auto user = manager()->getUserManager().getUser(name);
			accounts->addValue(Text::toT(name) + (user && user->isAdmin() ? T_(" (administrator)") : tstring()));
		}

		auto found = std::find(names.begin(), names.end(), previous);
		accounts->setSelected(names.empty() ? -1 : (found == names.end() ? 0 : static_cast<int>(found - names.begin())));
	}

	changePassword->setEnabled(!names.empty());
	removeAccount->setEnabled(!names.empty());
}

void WebServerTab::handleAddAccount() {
	ParamDlg dlg(this, T_("Add a web server administrator"));
	dlg.addTextBox(T_("User name (letters, digits and _)"));
	dlg.addTextBox(T_("Password"), Util::emptyStringT, true);
	dlg.addTextBox(T_("Type the password again"), Util::emptyStringT, true);
	if(dlg.run() != IDOK) {
		return;
	}

	const auto& values = dlg.getValues();
	auto name = Text::fromT(values[0]);
	Util::trim(name);
	if(!WebUser::validateUsername(name)) {
		showError(T_("The user name may only have letters, digits and underscores, up to 64 of them."));
		return;
	}
	if(values[1].size() < minPasswordLength) {
		showError(str(TF_("The password must have at least %1% characters.") % minPasswordLength));
		return;
	}
	if(values[1] != values[2]) {
		showError(T_("The two passwords don't match."));
		return;
	}

	auto user = std::make_shared<WebUser>(name, true);
	{
		auto utf8 = Text::fromT(values[1]);
		user->setPassword(utf8);
		::SecureZeroMemory(&utf8[0], utf8.size());
	}

	if(!manager()->getUserManager().addUser(user)) {
		showError(T_("An account with this name exists already."));
		return;
	}

	saveWebFiles();
	updateAccounts();
}

void WebServerTab::handleChangePassword() {
	const auto name = selectedAccount();
	auto user = manager()->getUserManager().getUser(name);
	if(!user) {
		return;
	}

	ParamDlg dlg(this, T_("Change the password of ") + Text::toT(name));
	dlg.addTextBox(T_("New password"), Util::emptyStringT, true);
	dlg.addTextBox(T_("Type the password again"), Util::emptyStringT, true);
	if(dlg.run() != IDOK) {
		return;
	}

	const auto& values = dlg.getValues();
	if(values[0].size() < minPasswordLength) {
		showError(str(TF_("The password must have at least %1% characters.") % minPasswordLength));
		return;
	}
	if(values[0] != values[1]) {
		showError(T_("The two passwords don't match."));
		return;
	}

	{
		auto utf8 = Text::fromT(values[0]);
		user->setPassword(utf8);
		::SecureZeroMemory(&utf8[0], utf8.size());
	}

	// The account's sessions end: whoever was logged in with the old password has to log in again.
	manager()->getUserManager().updateUser(user, true);
	saveWebFiles();
}

void WebServerTab::handleRemoveAccount() {
	const auto name = selectedAccount();
	auto& users = manager()->getUserManager();
	auto user = users.getUser(name);
	if(!user) {
		return;
	}

	if(user->isAdmin()) {
		const auto all = users.getUsers();
		const auto admins = std::count_if(all.begin(), all.end(), [](const dcpp::web::WebUserPtr& u) { return u->isAdmin(); });
		if(admins <= 1) {
			showError(T_("This is the last administrator. Add another one first: the server can't run without."));
			return;
		}
	}

	if(dwt::MessageBox(this).show(T_("Remove the account ") + Text::toT(name) + T_("? Its sessions end now."),
		T_("Web server"), dwt::MessageBox::BOX_YESNO, dwt::MessageBox::BOX_ICONQUESTION) != IDYES)
	{
		return;
	}

	users.removeUser(name);
	saveWebFiles();
	updateAccounts();
}
