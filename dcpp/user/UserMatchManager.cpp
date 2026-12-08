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

#include "stdinc.h"
#include <dcpp/user/UserMatchManager.h>

#include <dcpp/hub/Client.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/core/header/format.h>
#include <dcpp/core/io/xml/SimpleXML.h>
#include <dcpp/core/version.h>

namespace dcpp {

namespace {

/** The user a definition made by ignoreChat ignores; none for any other definition. */
UserMatchManager::IgnoredUser ignoredBy(const UserMatch& match) {
	UserMatchManager::IgnoredUser ret;
	if(!match.isSet(UserMatch::GENERATED) || !match.isSet(UserMatch::IGNORE_CHAT)) {
		return ret;
	}

	const auto exact = [](const UserMatch::Rule& rule, int field) {
		return rule.field == field && rule.getMethod() == UserMatch::Rule::EXACT && !rule.pattern.empty();
	};

	auto cm = ClientManager::getInstance();
	const auto& rules = match.rules;
	if(rules.size() == 1 && exact(rules[0], UserMatch::Rule::CID) && rules[0].pattern.size() == 39) {
		ret.user = cm->getUser(CID(rules[0].pattern));
	} else if(rules.size() == 2 && exact(rules[0], UserMatch::Rule::NICK) && exact(rules[1], UserMatch::Rule::HUB_ADDRESS)) {
		ret.user = cm->getUser(rules[0].pattern, rules[1].pattern);
		ret.nick = rules[0].pattern;
	}
	return ret;
}

}

UserMatchManager::UserMatchManager() {
	SettingsManager::getInstance()->addListener(this);
}

UserMatchManager::~UserMatchManager() {
	SettingsManager::getInstance()->removeListener(this);
}

UserMatchManager::UserMatches UserMatchManager::getList() const {
	std::shared_lock<std::shared_mutex> lock(mutex);
	return list;
}

Style UserMatchManager::getStyle(const string& styleId) const {
	std::shared_lock<std::shared_mutex> lock(mutex);
	const auto found = styleIndices.find(styleId);
	return found != styleIndices.end() ? list[found->second].style : Style();
}

Style UserMatchManager::resolveStyle(const Style& snapshot) const {
	if(snapshot.matchingStyles.empty()) return snapshot;
	std::shared_lock<std::shared_mutex> lock(mutex);
	Style style;
	auto fontIndex = list.size(), textIndex = list.size(), bgIndex = list.size();
	for(const auto& id : snapshot.matchingStyles) {
		const auto found = styleIndices.find(id);
		if(found == styleIndices.end()) continue;
		const auto index = found->second;
		const auto& current = list[index].style;
		// Use current rule priority even if definitions have been reordered.
		if(index < fontIndex && !current.font.empty()) {
			style.font = current.font;
			style.fontSource = id;
			fontIndex = index;
		}
		if(index < textIndex && current.textColor >= 0) {
			style.textColor = current.textColor;
			style.textSource = id;
			textIndex = index;
		}
		if(index < bgIndex && current.bgColor >= 0) {
			style.bgColor = current.bgColor;
			style.bgSource = id;
			bgIndex = index;
		}
	}
	return style;
}

void UserMatchManager::setList(UserMatches&& newList, bool updateUsers) {
	// A caller may clone a definition. Keep the first identity and give each
	// additional copy a new one so retained chat never resolves to its sibling.
	unordered_set<string> ids;
	for(auto& match : newList) {
		if(match.styleId.empty() || !ids.insert(match.styleId).second) {
			do { match.styleId = UserMatch().styleId; } while(!ids.insert(match.styleId).second);
		}
	}
	std::unordered_map<string, size_t> newIndices;
	for(size_t i = 0; i < newList.size(); ++i) newIndices.emplace(newList[i].styleId, i);

	{
		std::unique_lock<std::shared_mutex> lock(mutex);
		if(list.empty() && newList.empty()) return;
		const_cast<UserMatches&>(list) = move(newList);
		styleIndices = move(newIndices);
	}

	fire(UserMatchManagerListener::ListChanged());

	if(updateUsers) {
		/* this is here as a convenience because user properties have to be refreshed most of the
		time when the matching list has been modified. */
		ClientManager::getInstance()->updateUsers();
	}
}

void UserMatchManager::match(OnlineUser& user) const {
	std::shared_lock<std::shared_mutex> lock(mutex);

	auto& identity = user.getIdentity();

	bool chatSet = false;
	Style style;

	for(auto& i: list) {
		if(i.match(user)) {
			style.matchingStyles.push_back(i.styleId);

			if(!chatSet && (i.isSet(UserMatch::FORCE_CHAT) || i.isSet(UserMatch::IGNORE_CHAT))) {
				identity.setNoChat(i.isSet(UserMatch::IGNORE_CHAT));
				chatSet = true;
			}

			if(style.font.empty() && !i.style.font.empty()) {
				style.font = i.style.font;
				style.fontSource = i.styleId;
			}

			if(style.textColor < 0 && i.style.textColor >= 0) {
				style.textColor = i.style.textColor;
				style.textSource = i.styleId;
			}

			if(style.bgColor < 0 && i.style.bgColor >= 0) {
				style.bgColor = i.style.bgColor;
				style.bgSource = i.styleId;
			}
		}
	}

	if(!chatSet) { identity.setNoChat(false); }
	identity.setStyle(std::move(style));
}

pair<bool, bool> UserMatchManager::checkPredef() const {
	std::shared_lock<std::shared_mutex> lock(mutex);
	pair<bool, bool> ret(false, false);
	for(auto& i: list) {
		if(i.isSet(UserMatch::PREDEFINED)) {
			if(i.isSet(UserMatch::FAVS)) { ret.first = true; }
			else if(i.isSet(UserMatch::OPS)) { ret.second = true; }
			if(ret.first && ret.second) { break; }
		}
	}
	return ret;
}

unordered_set<string> UserMatchManager::getFonts() const {
	std::shared_lock<std::shared_mutex> lock(mutex);
	unordered_set<string> ret;
	for(auto& i: list) {
		if(!i.style.font.empty()) {
			ret.insert(i.style.font);
		}
	}
	return ret;
}

void UserMatchManager::ignoreChat(const HintedUser& user, bool ignore) {
	auto lock = ClientManager::getInstance()->lock();
	auto ou = ClientManager::getInstance()->findOnlineUserHint(user);
	if(!ou) {
		return;
	}
	auto nick = ou->getIdentity().getNick();
	// no need to re-match all users; just update this one.
	ou->getIdentity().setNoChat(ignore);
	lock.unlock();

	UserMatch matcher;
	matcher.setFlag(UserMatch::GENERATED);
	matcher.setFlag(ignore ? UserMatch::IGNORE_CHAT : UserMatch::FORCE_CHAT);

	matcher.name = str(F_("%1% %2% (added by %3%)") % (ignore ? _("Ignore") : _("Un-ignore")) % nick % APPNAME);

	if(!user.user->isNMDC()) {
		// for ADC, just match the CID.
		UserMatch::Rule rule;
		rule.field = UserMatch::Rule::CID;
		rule.pattern = user.user->getCID().toBase32();
		rule.setMethod(UserMatch::Rule::EXACT);
		matcher.addRule(std::move(rule));

	} else {
		// for NMDC, match both the nick and the hub name.
		UserMatch::Rule rule;
		rule.field = UserMatch::Rule::NICK;
		rule.pattern = nick;
		rule.setMethod(UserMatch::Rule::EXACT);
		matcher.addRule(std::move(rule));

		rule = UserMatch::Rule();
		rule.field = UserMatch::Rule::HUB_ADDRESS;
		rule.pattern = user.hint;
		rule.setMethod(UserMatch::Rule::EXACT);
		matcher.addRule(std::move(rule));
	}

	auto newList = list;

	// see if an automatic matcher with these rules already exists.
	for(auto i = newList.begin(), iend = newList.end(); i != iend; ++i) {
		if(i->isSet(UserMatch::GENERATED) && i->rules == matcher.rules) {
			matcher.styleId = i->styleId;
			matcher.style = i->style;
			newList.erase(i);
			break;
		}
	}

	newList.insert(newList.begin(), std::move(matcher));
	setList(move(newList), false);
}

vector<UserMatchManager::IgnoredUser> UserMatchManager::getIgnoredUsers() const {
	vector<IgnoredUser> ret;
	unordered_set<string> seen;
	for(const auto& match: getList()) {
		auto ignored = ignoredBy(match);
		if(ignored.user && seen.insert(ignored.user->getCID().toBase32()).second) {
			ret.push_back(std::move(ignored));
		}
	}
	return ret;
}

bool UserMatchManager::removeIgnore(const CID& cid) {
	auto newList = getList();
	const auto before = newList.size();
	newList.erase(std::remove_if(newList.begin(), newList.end(), [&cid](const UserMatch& match) {
		const auto ignored = ignoredBy(match);
		return ignored.user && ignored.user->getCID() == cid;
	}), newList.end());

	if(newList.size() == before) {
		return false;
	}
	setList(std::move(newList));
	return true;
}

void UserMatchManager::on(SettingsManagerListener::Load, SimpleXML& xml) noexcept {
	UserMatches newList;

	xml.resetCurrentChild();
	if(xml.findChild("UserMatches")) {

		xml.stepIn();

		while(xml.findChild("UserMatch")) {
			UserMatch match;

			match.name = xml.getChildAttrib("Name");

			if(xml.getBoolChildAttrib("Predefined")) { match.setFlag(UserMatch::PREDEFINED); }
			if(xml.getBoolChildAttrib("Generated")) { match.setFlag(UserMatch::GENERATED); }
			if(xml.getBoolChildAttrib("Favs")) { match.setFlag(UserMatch::FAVS); }
			if(xml.getBoolChildAttrib("Ops")) { match.setFlag(UserMatch::OPS); }
			if(xml.getBoolChildAttrib("Bots")) { match.setFlag(UserMatch::BOTS); }
			if(xml.getBoolChildAttrib("ForceChat")) { match.setFlag(UserMatch::FORCE_CHAT); }
			if(xml.getBoolChildAttrib("IgnoreChat")) { match.setFlag(UserMatch::IGNORE_CHAT); }

			match.style.font = xml.getChildAttrib("Font");
			match.style.textColor = xml.getIntChildAttrib("TextColor");
			match.style.bgColor = xml.getIntChildAttrib("BgColor");

			xml.stepIn();

			while(xml.findChild("Rule")) {
				UserMatch::Rule rule;

				rule.field = static_cast<decltype(rule.field)>(xml.getIntChildAttrib("Field"));
				rule.pattern = xml.getChildData();
				rule.setMethod(static_cast<UserMatch::Rule::Method>(xml.getIntChildAttrib("Method")));

				match.addRule(std::move(rule));
			}

			xml.stepOut();

			newList.push_back(std::move(match));
		}

		xml.stepOut();
	}

	setList(std::move(newList));
}

void UserMatchManager::on(SettingsManagerListener::Save, SimpleXML& xml) noexcept {
	std::shared_lock<std::shared_mutex> lock(mutex);

	xml.addTag("UserMatches");
	xml.stepIn();
	for(auto& i: list) {
		xml.addTag("UserMatch");

		xml.addChildAttrib("Name", i.name);

		if(i.isSet(UserMatch::PREDEFINED)) { xml.addChildAttrib("Predefined", true); }
		if(i.isSet(UserMatch::GENERATED)) { xml.addChildAttrib("Generated", true); }
		if(i.isSet(UserMatch::FAVS)) { xml.addChildAttrib("Favs", true); }
		if(i.isSet(UserMatch::OPS)) { xml.addChildAttrib("Ops", true); }
		if(i.isSet(UserMatch::BOTS)) { xml.addChildAttrib("Bots", true); }
		if(i.isSet(UserMatch::FORCE_CHAT)) { xml.addChildAttrib("ForceChat", true); }
		if(i.isSet(UserMatch::IGNORE_CHAT)) { xml.addChildAttrib("IgnoreChat", true); }

		xml.addChildAttrib("Font", i.style.font);
		xml.addChildAttrib("TextColor", i.style.textColor);
		xml.addChildAttrib("BgColor", i.style.bgColor);

		xml.stepIn();
		for(auto& rule: i.rules) {
			xml.addTag("Rule", rule.pattern);
			xml.addChildAttrib("Field", rule.field);
			xml.addChildAttrib("Method", rule.getMethod());
		}
		xml.stepOut();
	}
	xml.stepOut();
}

} // namespace dcpp
