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
#include <dcpp/web/modules/EventLog.h>

#include <dcpp/events/LogManager.h>

#include <algorithm>

namespace dcpp {
namespace web {

EventLog::EventLog() { }

EventLog::~EventLog() {
	stop();
}

void EventLog::start() {
	auto* log = LogManager::getInstance();
	{
		std::lock_guard<std::mutex> l(mutex);
		if(listening || !log) {
			return;
		}
		listening = true;
		messages.clear();
	}

	// Listen first so nothing logged in between is lost; a message seen both ways is rare and harmless.
	log->addListener(this);
	for(const auto& m: log->getLastLogs()) {
		add(m, true, false);
	}
}

void EventLog::stop() {
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!listening) {
			return;
		}
		listening = false;
	}

	if(auto* log = LogManager::getInstance()) {
		log->removeListener(this);
	}
}

void EventLog::add(const LogMessagePtr& message, bool read, bool notify) {
	EventMessage m;
	m.text = message->getText();
	m.time = message->getTime();
	m.severity = message->getSeverity();
	m.label = message->getArea();
	m.read = read;

	{
		std::lock_guard<std::mutex> l(mutex);
		m.id = nextId++;
		messages.push_back(m);
		while(messages.size() > maxMessages) {
			messages.pop_front();
		}
	}

	if(notify) {
		fire(EventLogListener::Message(), m);
		fire(EventLogListener::CountsChanged());
	}
}

void EventLog::on(LogManagerListener::Message, const LogMessagePtr& message) noexcept {
	try {
		add(message, false, true);
	} catch(const std::exception&) {
		// Out of memory: this message is lost, the log goes on.
	}
}

std::vector<EventMessage> EventLog::getLast(size_t maxCount) const {
	std::lock_guard<std::mutex> l(mutex);
	const auto count = std::min(maxCount, messages.size());
	return std::vector<EventMessage>(messages.end() - static_cast<std::ptrdiff_t>(count), messages.end());
}

EventCounts EventLog::getCounts() const {
	EventCounts c;
	std::lock_guard<std::mutex> l(mutex);
	c.total = messages.size();
	for(const auto& m: messages) {
		if(!m.read && m.severity < LogMessage::SEV_LAST) {
			++c.unread[m.severity];
		}
	}
	return c;
}

void EventLog::setRead() noexcept {
	{
		std::lock_guard<std::mutex> l(mutex);
		for(auto& m: messages) {
			m.read = true;
		}
	}
	fire(EventLogListener::CountsChanged());
}

void EventLog::clear() noexcept {
	{
		std::lock_guard<std::mutex> l(mutex);
		messages.clear();
	}
	fire(EventLogListener::CountsChanged());
}

}
}
