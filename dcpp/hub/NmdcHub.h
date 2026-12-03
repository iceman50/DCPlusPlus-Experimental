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

#ifndef DCPLUSPLUS_DCPP_NMDC_HUB_H
#define DCPLUSPLUS_DCPP_NMDC_HUB_H

#include <list>

#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/settings/SettingsManager.h>

#include <dcpp/forward.h>
#include <dcpp/core/thread/CriticalSection.h>
#include <dcpp/util/text/Text.h>
#include <dcpp/hub/Client.h>

namespace dcpp {

using std::list;

class NmdcHub : public Client, private Flags
{
public:
	using Client::send;
	using Client::connect;

	virtual void connect(const OnlineUser& aUser, const string&, ConnectionType);

	virtual bool hubMessage(const string& aMessage, bool /*thirdPerson*/ = false,
		bool /*explicitRichText*/ = false);
	virtual bool privateMessage(const OnlineUser& aUser, const string& aMessage, bool /*thirdPerson*/ = false,
		bool echo = true, bool /*explicitRichText*/ = false);
	virtual void sendUserCmd(const UserCommand& command, const ParamMap& params);
	virtual void search(int aSizeType, int64_t aSize, int aFileType, const string& aString, const string& aToken, const StringList& aExtList, const string& aKey = Util::emptyString);
	// Escaped like chat: hubs store passwords set through chat commands as the client sent them,
	// and a raw "|" would end the command early.
	virtual void password(const string& aPass) { send("$MyPass " + fromUtf8(escape(aPass)) + "|"); }
	virtual void infoImpl() { myInfo(false); }

	virtual size_t getUserCount() const { Lock l(cs); return users.size(); }
	virtual int64_t getAvailable() const;

	static string escape(const string& str) { return validateMessage(str, false); }
	static string unescape(const string& str) { return validateMessage(str, true); }

	enum StatusFrameType {
		STATUS_FRAME_NORMAL,
		STATUS_FRAME_SPOOF,
		STATUS_FRAME_DESYNC
	};

	/** Classify hub status frames that could impersonate local client output. */
	static StatusFrameType classifyStatusFrame(const string& line) noexcept;
	/** Preserve normal hub banner layout; render forged local-status text single-line safe. */
	static string sanitizeStatusMessage(const string& line);

	void emulateCommand(const string& cmd) { onLine(cmd); }
	virtual void send(const AdcCommand&) { dcassert(0); }

	static string validateMessage(string tmp, bool reverse);
	
private:
	friend class ClientManager;
	enum SupportFlags {
		SUPPORTS_USERCOMMAND = 0x01,
		SUPPORTS_NOGETINFO = 0x02,
		SUPPORTS_USERIP2 = 0x04
	};

	mutable CriticalSection cs;

	unordered_map<string, OnlineUser*, noCaseStringHash, noCaseStringEq> users;

	int supportFlags;

	uint64_t lastUpdate;
	string lastMyInfoA;
	string lastMyInfoB;
	string lastMyInfoC;
	string lastMyInfoD;
	string localIp;

	// The second is a tick in milliseconds; 32 bits wrap after 49.7 days, after which every entry looked expired and flood detection stopped.
	typedef list<pair<string, uint64_t> > FloodMap;
	typedef FloodMap::iterator FloodIter;
	FloodMap seekers;
	FloodMap flooders;

	NmdcHub(const string& aHubURL, bool secure = false);
	virtual ~NmdcHub();

	void clearUsers();
	void onLine(const string& aLine, int statusFlags = ClientListener::FLAG_NORMAL) noexcept;

	/** Advisory only: tells the user when the text this hub sends doesn't fit the encoding it is set
	to use. The bytes are never decoded using the guess. */
	void checkEncoding(const string& aLine) noexcept;
	string encodingChecked;
	int encodingChecks;

	OnlineUser& getUser(const string& aNick);
	OnlineUser* findUser(const string& aNick);
	void putUser(const string& aNick);

	string toUtf8(const string& str) const { return Text::nmdcToUtf8(str, getEncoding()); }
	string fromUtf8(const string& str) const { return Text::fromUtf8(str, getEncoding()); }

	void privateMessage(const string& nick, const string& aMessage);
	void validateNick(const string& aNick) { send("$ValidateNick " + fromUtf8(aNick) + "|"); }
	void key(const string& aKey) { send("$Key " + aKey + "|"); }
	void version() { send("$Version 1,0091|"); }
	void getNickList() { send("$GetNickList|"); }
	void connectToMe(const OnlineUser& aUser);
	void revConnectToMe(const OnlineUser& aUser);
	void myInfo(bool alwaysSend);
	void supports(const StringList& feat);
	void clearFlooders(uint64_t tick);
	bool isProtectedIP(const string& ip);

	void updateFromTag(Identity& id, const string& tag);
	void refreshLocalIp() noexcept;

	/** split an "IP:port" string in 2. */
	static pair<string, string> parseIpPort(const string& aIpPort);

	virtual void checkNick(string& nick);
	virtual bool v4only() const { return true; }

	// TimerManagerListener
	virtual void on(Second, uint64_t aTick) noexcept;
	virtual void on(Minute, uint64_t aTick) noexcept;

	virtual void on(Connected) noexcept;
	virtual void on(Line, const string& l) noexcept;
	virtual void on(Failed, const string&) noexcept;

	OnlineUserList getUsers() const;
};

} // namespace dcpp

#endif // !defined(NMDC_HUB_H)
