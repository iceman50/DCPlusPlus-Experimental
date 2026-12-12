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
#include <dcpp/util/Util.h>
#include <win32/util/ControlSeeds.h>
#include <win32/util/IconManager.h>
#include <win32/settings/ConnectivityPage.h>

#include <dcpp/core/header/format.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/core/version.h>

#include <dwt/widgets/Grid.h>
#include <dwt/widgets/GroupBox.h>
#include <dwt/widgets/Label.h>
#include <dwt/widgets/MessageBox.h>

#include <win32/settings/ConnectivityManualPage.h>
#include <win32/resource.h>
#include <win32/settings/base/SettingsDialog.h>

using dwt::Grid;
using dwt::GridInfo;
using dwt::GroupBox;

ConnectivityPage::ConnectivityPage(dwt::Widget* parent) :
PropPage(parent, 2, 1),
autoDetect(0),
detectNow(0),
log(0),
edit(0),
firewallStatus(0),
allowFirewall(0)
{
	setHelpId(IDH_CONNECTIVITYPAGE);

	grid->column(0).mode = GridInfo::FILL;
	grid->row(0).mode = GridInfo::FILL;
	grid->row(0).align = GridInfo::STRETCH;

	{
		auto group = grid->addChild(GroupBox::Seed(T_("Automatic connectivity setup")));
		group->setHelpId(IDH_SETTINGS_CONNECTIVITY_AUTODETECT);

		auto cur = group->addChild(Grid::Seed(3, 1));
		cur->column(0).mode = GridInfo::FILL;
		cur->row(1).mode = GridInfo::FILL;
		cur->row(1).align = GridInfo::STRETCH;

		auto cur2 = cur->addChild(Grid::Seed(1, 2));
		cur2->column(1).mode = GridInfo::FILL;
		cur2->column(1).align = GridInfo::BOTTOM_RIGHT;

		autoDetect = cur2->addChild(CheckBox::Seed(T_("Let DC++ determine the best connectivity settings")));
		items.emplace_back(autoDetect, SettingsManager::AUTO_DETECT_CONNECTION, PropPage::T_BOOL);
		autoDetect->onClicked([this] { handleAutoClicked(); });

		detectNow = cur2->addChild(Button::Seed(T_("Detect now")));
		detectNow->setHelpId(IDH_SETTINGS_CONNECTIVITY_DETECT_NOW);
		detectNow->onClicked([] { ConnectivityManager::getInstance()->detectConnection(); });

		group = cur->addChild(GroupBox::Seed(T_("Detection log")));
		group->setHelpId(IDH_SETTINGS_CONNECTIVITY_DETECTION_LOG);

		log = group->addChild(ControlSeeds::Dialog::richTextBox);

		cur2 = cur->addChild(Grid::Seed(1, 1));
		cur2->column(0).mode = GridInfo::FILL;
		cur2->column(0).align = GridInfo::BOTTOM_RIGHT;

		edit = cur2->addChild(Button::Seed(T_("Edit detected settings")));
		edit->setHelpId(IDH_SETTINGS_CONNECTIVITY_EDIT);
		edit->setImage(IconManager::buttonIcon(IDI_CONN_GREY));
		edit->onClicked([this] { handleEdit(); });
	}

	{
		auto group = grid->addChild(GroupBox::Seed(T_("Windows Firewall")));
		group->setHelpId(IDH_SETTINGS_CONNECTIVITY_FIREWALL);

		auto cur = group->addChild(Grid::Seed(2, 1));
		cur->column(0).mode = GridInfo::FILL;
		cur->column(0).align = GridInfo::STRETCH;

		// the status wraps; labels only measure one line, so its row has room for a few.
		firewallStatus = cur->addChild(Label::Seed());
		firewallStatus->setHelpId(IDH_SETTINGS_CONNECTIVITY_FIREWALL);
		cur->row(0).mode = GridInfo::STATIC;
		cur->row(0).size = firewallStatus->getTextSize(_T("Ag")).y * 5;
		cur->row(0).align = GridInfo::STRETCH;

		auto cur2 = cur->addChild(Grid::Seed(1, 1));
		cur2->column(0).mode = GridInfo::FILL;
		cur2->column(0).align = GridInfo::BOTTOM_RIGHT;

		allowFirewall = cur2->addChild(Button::Seed(T_("Allow DC++ in Windows Firewall")));
		allowFirewall->setHelpId(IDH_SETTINGS_CONNECTIVITY_FIREWALL_ALLOW);
		allowFirewall->setElevationRequired();
		allowFirewall->onClicked([this] { ConnectivityManager::getInstance()->allowInFirewall(getRoot()->handle()); });
	}

	PropPage::read(items);

	callAsync([this] {
		updateAuto();
	});

	if(SETTING(AUTO_DETECT_CONNECTION)) {
		const auto& status4 = ConnectivityManager::getInstance()->getStatus(false);
		const auto& status6 = ConnectivityManager::getInstance()->getStatus(true);
		if(!status4.empty()) {
			addLogLine(Text::toT(str(F_("IPv4: %1%") % status4)));
		}
		if(!status6.empty()) {
			addLogLine(Text::toT(str(F_("IPv6: %1%") % status6)));
		}
	} else {
		addLogLine(T_("Automatic connectivity setup is currently disabled"));
	}

	ConnectivityManager::getInstance()->addListener(this);

	updateFirewall();
	// the firewall may have changed since the last check.
	if(!ConnectivityManager::getInstance()->isRunning()) {
		ConnectivityManager::getInstance()->checkFirewall();
	}
}

ConnectivityPage::~ConnectivityPage() {
	ConnectivityManager::getInstance()->removeListener(this);
}

void ConnectivityPage::handleAutoClicked() {
	// apply immediately so that ConnectivityManager updates.
	SettingsManager::getInstance()->set(SettingsManager::AUTO_DETECT_CONNECTION, autoDetect->getChecked());
	ConnectivityManager::getInstance()->fire(ConnectivityManagerListener::SettingChanged());
}

void ConnectivityPage::handleEdit() {
	if(dwt::MessageBox(this).show(T_(
		"Automatic connectivity setup will be disabled.\n\n"
		"Manually configured settings will be overwritten by automatically detected ones.\n\n"
		"Proceed?"), _T(APPNAME) _T(" ") _T(VERSIONSTRING), dwt::MessageBox::BOX_YESNO, dwt::MessageBox::BOX_ICONQUESTION) == IDYES)
	{
		ConnectivityManager::getInstance()->editAutoSettings();
		static_cast<SettingsDialog*>(getRoot())->activatePage<ConnectivityManualPage>();
	}
}

void ConnectivityPage::updateAuto() {
	bool enable = SETTING(AUTO_DETECT_CONNECTION);
	autoDetect->setChecked(enable);

	enable = enable && !ConnectivityManager::getInstance()->isRunning();
	detectNow->setEnabled(enable);
	edit->setEnabled(enable && ConnectivityManager::getInstance()->ok());
}

void ConnectivityPage::updateFirewall() {
	const auto firewall = ConnectivityManager::getInstance()->getFirewall();
	tstring text;
	switch(firewall.state) {
	case ConnectivityManager::FirewallState::NOT_CHECKED:
		text = T_("Windows Firewall will be checked once the connectivity settings are applied.");
		break;
	case ConnectivityManager::FirewallState::NOT_NEEDED:
		text = T_("DC++ is not in active mode, so other users don't connect to it and Windows Firewall doesn't matter.");
		break;
	case ConnectivityManager::FirewallState::CHECKING:
		text = firewall.fixing ? T_("Allowing DC++ in Windows Firewall...") : T_("Checking Windows Firewall...");
		break;
	case ConnectivityManager::FirewallState::CHECKED:
		text = Text::toT(WindowsFirewall::describe(firewall.verdict));
		if(firewall.verdict.canFix) {
			text += _T(" ");
			text += T_("Press the button below to allow DC++ on private and domain networks; Windows asks for administrator permission.");
		}
		break;
	}

	firewallStatus->setText(text);
	allowFirewall->setEnabled(firewall.state == ConnectivityManager::FirewallState::CHECKED &&
		firewall.verdict.canFix && !firewall.fixing);
}

void ConnectivityPage::addLogLine(const tstring& msg) {
	/// @todo factor out to dwt
	log->addTextSteady(Text::toT("{\\urtf1\n") + log->rtfEscape(msg + Text::toT("\r\n")) + Text::toT("}\n"));
}

void ConnectivityPage::on(Message, const string& message) noexcept {
	callAsync([this, message] { addLogLine(Text::toT(message)); });
}

void ConnectivityPage::on(Started) noexcept {
	callAsync([this] {
		detectNow->setEnabled(false);
		this->log->setText(Util::emptyStringT);
		edit->setEnabled(false);
		autoDetect->setEnabled(false);
	});
}

void ConnectivityPage::on(Finished) noexcept {
	callAsync([this] {
		detectNow->setEnabled(true);
		edit->setEnabled(true);
		autoDetect->setEnabled(true);
	});
}

void ConnectivityPage::on(SettingChanged) noexcept {
	callAsync([this] { updateAuto(); });
}

void ConnectivityPage::on(FirewallChanged) noexcept {
	callAsync([this] { updateFirewall(); });
}
