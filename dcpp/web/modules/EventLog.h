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

#ifndef DCPLUSPLUS_DCPP_WEB_EVENT_LOG_H
#define DCPLUSPLUS_DCPP_WEB_EVENT_LOG_H

#include <dcpp/core/Speaker.h>
#include <dcpp/events/LogManagerListener.h>

#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

/** One entry of the event log as the web UI shows it. */
struct EventMessage {
	uint32_t id = 0;
	std::string text;
	time_t time = 0;
	LogMessage::Severity severity = LogMessage::SEV_INFO;
	std::string label;
	bool read = false;
};

struct EventCounts {
	size_t total = 0;
	/** Unread messages by severity. */
	size_t unread[LogMessage::SEV_LAST] = { 0 };
};

class EventLogListener {
public:
	virtual ~EventLogListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	typedef X<0> Message;
	/** The counts changed (a message arrived, the log was cleared or marked as read). */
	typedef X<1> CountsChanged;

	virtual void on(Message, const EventMessage&) noexcept { }
	virtual void on(CountsChanged) noexcept { }
};

/**
 * The client's event log (the system log) with the read state the web UI keeps for it. It holds
 * the last messages, a message is unread until someone marks the log as read, and the whole thing is
 * shared by every web session. It only listens to the log while the web server runs.
 */
class EventLog : public Speaker<EventLogListener>, private LogManagerListener {
public:
	static constexpr size_t maxMessages = 1000;

	EventLog();
	~EventLog();

	/** Begin collecting; the log starts with what the client has logged so far. */
	void start();
	void stop();

	/** The last messages, oldest first. */
	std::vector<EventMessage> getLast(size_t maxCount) const;
	EventCounts getCounts() const;

	void setRead() noexcept;
	void clear() noexcept;

private:
	void on(LogManagerListener::Message, const LogMessagePtr& message) noexcept override;
	void add(const LogMessagePtr& message, bool read, bool notify);

	mutable std::mutex mutex;
	std::deque<EventMessage> messages;
	uint32_t nextId = 1;
	bool listening = false;
};

}
}

#endif
