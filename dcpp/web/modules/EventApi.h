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

#ifndef DCPLUSPLUS_DCPP_WEB_EVENT_API_H
#define DCPLUSPLUS_DCPP_WEB_EVENT_API_H

#include <dcpp/web/api/ApiModule.h>
#include <dcpp/web/modules/EventLog.h>

namespace dcpp {
namespace web {

/** "events": the client's event (system) log. */
class EventApi : public SubscribableApiModule, private EventLogListener {
public:
	explicit EventApi(Session* session);
	~EventApi() override;

	static json serializeMessage(const EventMessage& message);
	static json serializeCounts(const EventCounts& counts);
	/** The word the API uses for a severity ("" for one it doesn't know). */
	static std::string severityToString(LogMessage::Severity severity);
	/** @throws JsonException for a word that isn't a severity */
	static LogMessage::Severity parseSeverity(const std::string& word, const std::string& field);

private:
	int handleRead(ApiRequest& request);
	int handleGetCounts(ApiRequest& request);
	int handleGetMessages(ApiRequest& request);
	int handleClear(ApiRequest& request);
	int handlePostMessage(ApiRequest& request);

	void on(EventLogListener::Message, const EventMessage& message) noexcept override;
	void on(EventLogListener::CountsChanged) noexcept override;

	EventLog& log;
};

}
}

#endif
