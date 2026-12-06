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

#include "stdinc.h"
#include <dcpp/web/modules/EventApi.h>

#include <dcpp/events/LogManager.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUser.h>

namespace dcpp {
namespace web {

EventApi::EventApi(Session* s) : SubscribableApiModule(s, Access::EVENTS_VIEW), log(s->getServer()->getEventLog()) {
	createSubscriptions({ "event_message", "event_counts" });

	handler(Access::EVENTS_VIEW, METHOD_POST, { Param::exact("read") }, &EventApi::handleRead);
	handler(Access::EVENTS_VIEW, METHOD_GET, { Param::exact("counts") }, &EventApi::handleGetCounts);
	handler(Access::EVENTS_VIEW, METHOD_GET, { Param::number("max_count") }, &EventApi::handleGetMessages);
	handler(Access::EVENTS_EDIT, METHOD_DELETE, {}, &EventApi::handleClear);
	handler(Access::EVENTS_EDIT, METHOD_POST, {}, &EventApi::handlePostMessage);

	log.addListener(this);
}

EventApi::~EventApi() {
	log.removeListener(this);
}

std::string EventApi::severityToString(LogMessage::Severity severity) {
	switch(severity) {
	case LogMessage::SEV_VERBOSE: return "verbose";
	case LogMessage::SEV_INFO: return "info";
	case LogMessage::SEV_WARNING: return "warning";
	case LogMessage::SEV_ERROR: return "error";
	default: return std::string();
	}
}

LogMessage::Severity EventApi::parseSeverity(const std::string& word, const std::string& field) {
	if(word == "verbose") return LogMessage::SEV_VERBOSE;
	// This client has no separate notification level.
	if(word == "info" || word == "notify") return LogMessage::SEV_INFO;
	if(word == "warning") return LogMessage::SEV_WARNING;
	if(word == "error") return LogMessage::SEV_ERROR;
	JsonUtil::throwError(field, JsonException::ERROR_INVALID, "Invalid severity: " + word);
}

json EventApi::serializeMessage(const EventMessage& m) {
	return {
		{ "id", m.id },
		{ "text", m.text },
		{ "time", m.time },
		{ "severity", severityToString(m.severity) },
		{ "label", m.label },
		{ "is_read", m.read },
		{ "highlights", json::array() },
		{ "type", "system" }
	};
}

json EventApi::serializeCounts(const EventCounts& c) {
	return {
		{ "total", c.total },
		{ "unread", {
			{ "verbose", c.unread[LogMessage::SEV_VERBOSE] },
			{ "info", c.unread[LogMessage::SEV_INFO] },
			{ "warning", c.unread[LogMessage::SEV_WARNING] },
			{ "error", c.unread[LogMessage::SEV_ERROR] }
		} }
	};
}

int EventApi::handleRead(ApiRequest&) {
	log.setRead();
	return status::no_content;
}

int EventApi::handleGetCounts(ApiRequest& request) {
	request.setResponseBody(serializeCounts(log.getCounts()));
	return status::ok;
}

int EventApi::handleGetMessages(ApiRequest& request) {
	auto list = json::array();
	for(const auto& m: log.getLast(static_cast<size_t>(request.getRangeParam("max_count")))) {
		list.push_back(serializeMessage(m));
	}
	request.setResponseBody(list);
	return status::ok;
}

int EventApi::handleClear(ApiRequest&) {
	log.clear();
	return status::no_content;
}

int EventApi::handlePostMessage(ApiRequest& request) {
	const auto& body = request.getRequestBody();
	const auto text = JsonUtil::getField<std::string>("text", body, false);
	const auto severity = parseSeverity(JsonUtil::getField<std::string>("severity", body, false), "severity");
	// The label tells who posted it.
	LogManager::getInstance()->message(text, severity, session->getUser()->getUserName());
	return status::no_content;
}

void EventApi::on(EventLogListener::Message, const EventMessage& message) noexcept {
	if(!subscriptionActive("event_message")) {
		return;
	}

	// The log can be written from inside any lock in the client: send from a worker instead.
	addAsyncTask([this, message] {
		maybeSend("event_message", [&] { return serializeMessage(message); });
	});
}

void EventApi::on(EventLogListener::CountsChanged) noexcept {
	if(!subscriptionActive("event_counts")) {
		return;
	}

	addAsyncTask([this] {
		maybeSend("event_counts", [&] { return serializeCounts(log.getCounts()); });
	});
}

}
}
