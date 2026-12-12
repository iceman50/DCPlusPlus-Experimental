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
#include <win32/components/DialogControls.h>
#include <win32/util/Encodings.h>
#include <win32/util/HelpService.h>
#include <win32/frames/favorites/FavHubProperties.h>
#include <win32/components/ShareProfileBox.h>

#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/favorites/HubEntry.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/core/version.h>

#include <dwt/widgets/Grid.h>
#include <dwt/widgets/Label.h>
#include <dwt/widgets/MessageBox.h>

#include <win32/resource.h>
#include <win32/frames/favorites/FavHubGroupsDlg.h>
#include <win32/frames/hub/HubFrame.h>
#include <win32/components/HoldRedraw.h>

using dwt::Grid;
using dwt::GridInfo;
using dwt::Label;

FavHubProperties::FavHubProperties(dwt::Widget* parent, FavoriteHubEntry *_entry) :
GridDialog(parent, 620, DS_CONTEXTHELP),
name(0),
tabText(nullptr),
address(0),
hubDescription(0),
nick(0),
password(0),
description(0),
email(0),
userIp(0),
userIp6(0),
encoding(0),
showJoins(0),
favShowJoins(0),
logMainChat(0),
allowPrivatePeers(nullptr),
userIconSize(nullptr),
groups(0),
entry(_entry)
{
	onInitDialog([this] { return handleInitDialog(); });
	onHelp(&HelpService::help);
}

FavHubProperties::~FavHubProperties() {
}

bool FavHubProperties::handleInitDialog() {
	setHelpId(IDH_FAVORITE_HUB);

	grid = addChild(Grid::Seed(6, 2));
	grid->column(0).mode = GridInfo::FILL;
	grid->column(1).mode = GridInfo::FILL;

	{
		auto group = grid->addChild(GroupBox::Seed(T_("Hub")));
		grid->setWidget(group, 0, 0, 1, 2);

		bool isAdcHub = Util::isAdcUrl(entry->getServer()) || Util::isAdcsUrl(entry->getServer());

		int rows = isAdcHub ? 4 : 5;

		auto cur = group->addChild(Grid::Seed(rows, 2));
		cur->column(0).align = GridInfo::BOTTOM_RIGHT;
		cur->column(1).mode = GridInfo::FILL;

		cur->addChild(Label::Seed(T_("Name")))->setHelpId(IDH_FAVORITE_HUB_NAME);
		name = cur->addChild(ControlSeeds::Dialog::textBox);
		name->setText(Text::toT(entry->getName()));
		name->setHelpId(IDH_FAVORITE_HUB_NAME);

		cur->addChild(Label::Seed(T_("Tab text")));
		tabText = cur->addChild(ControlSeeds::Dialog::textBox);
		tabText->setAccessibleName(T_("Tab text"));
		tabText->setCue(T_("Leave blank to use the hub name"));
		tabText->setText(Text::toT(entry->getTabText()));

		cur->addChild(Label::Seed(T_("Address")))->setHelpId(IDH_FAVORITE_HUB_ADDRESS);
		address = cur->addChild(ControlSeeds::Dialog::textBox);
		address->setText(Text::toT(entry->getServer()));
		address->setHelpId(IDH_FAVORITE_HUB_ADDRESS);
		DialogControls::preventSpaces(address);

		cur->addChild(Label::Seed(T_("Description")))->setHelpId(IDH_FAVORITE_HUB_DESC);
		hubDescription = cur->addChild(ControlSeeds::Dialog::textBox);
		hubDescription->setText(Text::toT(entry->getHubDescription()));
		hubDescription->setHelpId(IDH_FAVORITE_HUB_DESC);

		if(!isAdcHub)
		{
			cur->addChild(Label::Seed(T_("Encoding")))->setHelpId(IDH_FAVORITE_HUB_ENCODING);
			encoding = cur->addChild(ControlSeeds::Dialog::comboBox);
			encoding->setHelpId(IDH_FAVORITE_HUB_ENCODING);

			Encodings::fill(encoding, T_("Default"), entry->getEncoding());
		}
	}

	{
		auto group = grid->addChild(GroupBox::Seed(T_("Identification (leave blank for defaults)")));
		grid->setWidget(group, 1, 0, 1, 2);

		auto cur = group->addChild(Grid::Seed(6, 2));
		cur->column(0).align = GridInfo::BOTTOM_RIGHT;
		cur->column(1).mode = GridInfo::FILL;

		cur->addChild(Label::Seed(T_("Nick")))->setHelpId(IDH_FAVORITE_HUB_NICK);
		nick = cur->addChild(ControlSeeds::Dialog::textBox);
		nick->setText(Text::toT(entry->get(HubSettings::Nick)));
		nick->setHelpId(IDH_FAVORITE_HUB_NICK);
		DialogControls::preventSpaces(nick);

		cur->addChild(Label::Seed(T_("Password")))->setHelpId(IDH_FAVORITE_HUB_PASSWORD);
		password = cur->addChild(ControlSeeds::Dialog::textBox);
		password->setPassword();
		password->setText(Text::toT(entry->getPassword()));
		password->setHelpId(IDH_FAVORITE_HUB_PASSWORD);
		DialogControls::preventSpaces(password);

		cur->addChild(Label::Seed(T_("Description")))->setHelpId(IDH_FAVORITE_HUB_USER_DESC);
		description = cur->addChild(ControlSeeds::Dialog::textBox);
		description->setText(Text::toT(entry->get(HubSettings::Description)));
		description->setHelpId(IDH_FAVORITE_HUB_USER_DESC);

		cur->addChild(Label::Seed(T_("Email")))->setHelpId(IDH_FAVORITE_HUB_EMAIL);
		email = cur->addChild(ControlSeeds::Dialog::textBox);
		email->setText(Text::toT(entry->get(HubSettings::Email)));
		email->setHelpId(IDH_FAVORITE_HUB_EMAIL);

		cur->addChild(Label::Seed(T_("IPv4")))->setHelpId(IDH_FAVORITE_HUB_USER_IP);
		userIp = cur->addChild(ControlSeeds::Dialog::textBox);
		userIp->setText(Text::toT(entry->get(HubSettings::UserIp)));
		userIp->setHelpId(IDH_FAVORITE_HUB_USER_IP);
		DialogControls::preventSpaces(userIp);

		cur->addChild(Label::Seed(T_("IPv6")))->setHelpId(IDH_FAVORITE_HUB_USER_IP6);
		userIp6 = cur->addChild(ControlSeeds::Dialog::textBox);
		userIp6->setText(Text::toT(entry->get(HubSettings::UserIp6)));
		userIp6->setHelpId(IDH_FAVORITE_HUB_USER_IP6);
		DialogControls::preventSpaces(userIp6);
	}

	{
		auto cur = grid->addChild(Grid::Seed(5, 2));
		grid->setWidget(cur, 2, 0, 1, 2);
		cur->column(0).mode = GridInfo::FILL;
		cur->column(0).align = GridInfo::BOTTOM_RIGHT;

		cur->addChild(Label::Seed(T_("Show joins / parts in chat by default")));
		showJoins = cur->addChild(ControlSeeds::Dialog::comboBox);
		DialogControls::fillTriboolCombo(showJoins);
		showJoins->setSelected(toInt(entry->get(HubSettings::ShowJoins)));

		cur->addChild(Label::Seed(T_("Only show joins / parts for favorite users")));
		favShowJoins = cur->addChild(ControlSeeds::Dialog::comboBox);
		DialogControls::fillTriboolCombo(favShowJoins);
		favShowJoins->setSelected(toInt(entry->get(HubSettings::FavShowJoins)));

		cur->addChild(Label::Seed(T_("Log main chat")));
		logMainChat = cur->addChild(ControlSeeds::Dialog::comboBox);
		DialogControls::fillTriboolCombo(logMainChat);
		logMainChat->setSelected(toInt(entry->get(HubSettings::LogMainChat)));

		cur->addChild(Label::Seed(T_("Allow peers at private LAN addresses")))->setHelpId(IDH_FAVORITE_HUB_ALLOW_PRIVATE_PEERS);
		allowPrivatePeers = cur->addChild(ControlSeeds::Dialog::comboBox);
		allowPrivatePeers->setHelpId(IDH_FAVORITE_HUB_ALLOW_PRIVATE_PEERS);
		allowPrivatePeers->setAccessibleName(T_("Allow peers at private LAN addresses"));
		DialogControls::fillTriboolCombo(allowPrivatePeers);
		allowPrivatePeers->setSelected(toInt(entry->get(HubSettings::AllowPrivatePeers)));

		cur->addChild(Label::Seed(T_("User icon size")));
		userIconSize = cur->addChild(ControlSeeds::Dialog::comboBox);
		userIconSize->addValue(T_("Default"));
		int selectedSize = 0;
		for(size_t i = 0; i < std::size(HubSettings::userIconSizes); ++i) {
			userIconSize->addValue(Text::toT(std::to_string(HubSettings::userIconSizes[i])) + _T(" px"));
			if(entry->get(HubSettings::UserIconSize) == HubSettings::userIconSizes[i]) selectedSize = static_cast<int>(i + 1);
		}
		userIconSize->setSelected(selectedSize);
	}

	{
		auto group = grid->addChild(GroupBox::Seed(T_("Group")));
		grid->setWidget(group, 3, 0, 1, 2);

		auto cur = group->addChild(Grid::Seed(1, 2));
		cur->column(0).mode = GridInfo::FILL;

		auto seed = ControlSeeds::Dialog::comboBox;
		seed.style |= CBS_SORT;
		groups = cur->addChild(seed);
		groups->setHelpId(IDH_FAVORITE_HUB_GROUP);

		auto manage = cur->addChild(Button::Seed(T_("Manage &groups")));
		manage->setHelpId(IDH_FAVORITE_HUBS_MANAGE_GROUPS);
		manage->onClicked([this] { handleGroups(); });
	}

	shareProfile = std::make_unique<ShareProfileBox>(grid, 180);
	grid->setWidget(shareProfile->getBox(), 4, 0, 1, 2);
	shareProfile->getBox()->setHelpId(IDH_FAVORITE_HUB_SHARE);

	DialogControls::addDlgButtons(grid,
		[this] { handleOKClicked(); },
		[this] { endDialog(IDCANCEL); });

	fillGroups();
	updateInheritedShare();
	shareProfile->setProfile(entry->hasShareProfile() ?
		std::optional<std::set<string>>(entry->getShareDirectories()) : std::nullopt);
	groups->onSelectionChanged([this] { updateInheritedShare(); });

	setText(T_("Favorite Hub Properties"));

	layout();
	centerWindow();

	return false;
}

void FavHubProperties::handleOKClicked() {
	const auto oldServer = entry->getServer();
	// The group can change the share as well as the hub's own profile.
	std::set<string> oldShareDirectories;
	const auto oldShareProfile = FavoriteManager::getInstance()->getEffectiveShareProfile(*entry, oldShareDirectories);

	tstring addressText = address->getText();
	if(addressText.empty()) {
		dwt::MessageBox(this).show(T_("Hub address cannot be empty"), _T(APPNAME) _T(" ") _T(VERSIONSTRING), dwt::MessageBox::BOX_OK, dwt::MessageBox::BOX_ICONEXCLAMATION);
		return;
	}
	auto customTabText = Text::fromT(tabText->getText());
	Util::trim(customTabText);
	const auto iconSizeIndex = userIconSize->getSelected();
	const auto profile = shareProfile->getProfile();

	// Apply everything in one step under the favorites lock: network threads read
	// the address and share profile for every search and upload.
	FavoriteManager::getInstance()->editFavorite(entry, [&](FavoriteHubEntry& e) {
		e.setServer(Text::fromT(addressText));
		e.setName(Text::fromT(name->getText()));
		e.setTabText(customTabText);
		e.setHubDescription(Text::fromT(hubDescription->getText()));
		if(encoding) { // the box is optional.
			e.setEncoding(Encodings::selected(encoding));
		}
		e.get(HubSettings::Nick) = Text::fromT(nick->getText());
		e.setPassword(Text::fromT(password->getText()));
		e.get(HubSettings::Description) = Text::fromT(description->getText());
		e.get(HubSettings::Email) = Text::fromT(email->getText());
		e.get(HubSettings::UserIp) = Text::fromT(userIp->getText());
		e.get(HubSettings::UserIp6) = Text::fromT(userIp6->getText());
		e.get(HubSettings::ShowJoins) = to3bool(showJoins->getSelected());
		e.get(HubSettings::FavShowJoins) = to3bool(favShowJoins->getSelected());
		e.get(HubSettings::LogMainChat) = to3bool(logMainChat->getSelected());
		e.get(HubSettings::AllowPrivatePeers) = to3bool(allowPrivatePeers->getSelected());
		e.get(HubSettings::UserIconSize) = iconSizeIndex > 0 && static_cast<size_t>(iconSizeIndex - 1) < std::size(HubSettings::userIconSizes) ?
			HubSettings::userIconSizes[iconSizeIndex - 1] : HubSettings::getMinInt();
		e.setGroup(Text::fromT(groups->getText()));

		if(profile) {
			e.setShareDirectories(*profile);
		} else {
			e.clearShareProfile();
		}
	});
	HubFrame::refreshUserIconSizes();
	HubFrame::refreshTabTexts();
	std::set<string> newShareDirectories;
	const auto newShareProfile = FavoriteManager::getInstance()->getEffectiveShareProfile(*entry, newShareDirectories);
	if(oldShareProfile != newShareProfile || oldShareDirectories != newShareDirectories ||
		Util::stricmp(oldServer, entry->getServer()) != 0)
	{
		// Transfers that started under the previous profile stop; new requests use the new one.
		ConnectionManager::getInstance()->disconnectUploads(oldServer);
		ConnectionManager::getInstance()->disconnectUploads(entry->getServer());
	}
	ClientManager::getInstance()->infoUpdated();
	endDialog(IDOK);
}

void FavHubProperties::handleGroups() {
	FavHubGroupsDlg(this, entry).run();

	{
		HoldRedraw hold { groups };
		groups->clear();
		fillGroups();
	}
	updateInheritedShare();
}

void FavHubProperties::updateInheritedShare() {
	const auto group = Text::fromT(groups->getText());
	const auto& favHubGroups = FavoriteManager::getInstance()->getFavHubGroups();
	auto i = group.empty() ? favHubGroups.end() : favHubGroups.find(group);
	if(i != favHubGroups.end() && i->second.hasShareProfile()) {
		shareProfile->setInherited(str(TF_("Use the share profile of the group \"%1%\"") % Text::toT(group)),
			i->second.getShareDirectories());
	} else {
		shareProfile->setInherited(T_("Use the default share on this hub"), std::nullopt);
	}
	layout();
}

void FavHubProperties::fillGroups() {
	const string& entryGroup = entry->getGroup();
	bool needSel = true;

	groups->addValue(_T(""));

	for(auto& i: FavoriteManager::getInstance()->getFavHubGroups()) {
		const string& name = i.first;
		auto pos = groups->addValue(Text::toT(name));
		if(needSel && name == entryGroup) {
			groups->setSelected(pos);
			needSel = false;
		}
	}

	if(needSel)
		groups->setSelected(0);
}

