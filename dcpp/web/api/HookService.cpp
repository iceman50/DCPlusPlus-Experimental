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
#include <dcpp/web/api/HookService.h>

#include <dcpp/events/LogManager.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/api/WebUserManager.h>

#include <dcpp/web/WebServerSettings.h>

#include <algorithm>
#include <chrono>

namespace dcpp {
namespace web {

HookService::HookService(WebServerManager* server) : server(server) {
}

HookService::~HookService() {
}

bool HookService::subscribe(const Subscriber& subscriber) {
	std::lock_guard<std::mutex> l(mutex);
	auto& list = subscribers[subscriber.hookId];
	for(const auto& s: list) {
		if(s.id == subscriber.id) {
			return false;
		}
	}

	list.push_back(subscriber);
	return true;
}

bool HookService::unsubscribe(const std::string& hookId, const std::string& subscriberId, LocalSessionId sessionId) {
	std::vector<std::shared_ptr<Pending>> cancelled;
	bool removed = false;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = subscribers.find(hookId);
		if(i == subscribers.end()) {
			return false;
		}

		auto& list = i->second;
		auto s = std::find_if(list.begin(), list.end(), [&](const Subscriber& x) { return x.id == subscriberId && x.sessionId == sessionId; });
		if(s != list.end()) {
			list.erase(s);
			removed = true;
		}
		if(list.empty()) {
			subscribers.erase(i);
		}

		for(const auto& p: pending) {
			if(p.second->subscriber.hookId == hookId && p.second->subscriber.id == subscriberId && p.second->subscriber.sessionId == sessionId) {
				cancelled.push_back(p.second);
			}
		}
	}

	for(const auto& p: cancelled) {
		std::lock_guard<std::mutex> l(p->mutex);
		p->cancelled = true;
		p->cv.notify_all();
	}
	return removed;
}

std::vector<HookService::Subscriber> HookService::getSubscribers(const std::string& hookId) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = subscribers.find(hookId);
	return i == subscribers.end() ? std::vector<Subscriber>() : i->second;
}

bool HookService::hasSubscribers(const std::string& hookId) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = subscribers.find(hookId);
	return i != subscribers.end() && !i->second.empty();
}

HookService::Outcome HookService::fire(const std::string& hookId, int timeoutSeconds, const json& data) {
	Outcome outcome;
	if(!running) {
		return outcome;
	}

	// Every wait holds a thread of the request pool, and the answers come as requests too: leave some for them.
	const auto limit = std::max<int>(1, static_cast<int>(server->getSettings().get(WebServerSettings::SERVER_THREADS).num()) / 2);
	struct Slot {
		explicit Slot(std::atomic<int>& n) : n(n), taken(++n) { }
		~Slot() { --n; }
		std::atomic<int>& n;
		const int taken;
	} slot(firing);
	if(slot.taken > limit) {
		server->log("Action " + hookId + " was skipped, too many hooks are waiting for answers", LogMessage::SEV_WARNING);
		return outcome;
	}

	for(const auto& subscriber: getSubscribers(hookId)) {
		if(!running) {
			break;
		}

		auto session = server->getUserManager().getSession(subscriber.sessionId);
		if(!session) {
			continue;
		}

		auto p = std::make_shared<Pending>();
		p->subscriber = subscriber;
		const auto id = nextCompletion++;
		{
			std::lock_guard<std::mutex> l(mutex);
			pending[id] = p;
		}

		if(session->sendJson({ { "event", hookId }, { "completion_id", id }, { "data", data } })) {
			std::unique_lock<std::mutex> l(p->mutex);
			p->cv.wait_for(l, std::chrono::seconds(timeoutSeconds), [&] { return p->done || p->cancelled; });
		}

		{
			std::lock_guard<std::mutex> l(mutex);
			pending.erase(id);
		}

		Answer answer;
		bool answered, cancelled;
		{
			std::lock_guard<std::mutex> l(p->mutex);
			answered = p->done;
			cancelled = p->cancelled;
			answer = p->answer;
		}

		if(!answered) {
			if(!cancelled) {
				server->log("Action " + hookId + " timed out for subscriber " + subscriber.name, LogMessage::SEV_ERROR);
			}
			continue;
		}

		if(answer.rejected) {
			outcome.rejected = true;
			outcome.rejection = answer;
			return outcome;
		}

		outcome.answers.push_back(std::move(answer));
	}

	return outcome;
}

void HookService::throwIfRejected(const Outcome& outcome) {
	if(outcome.rejected) {
		throw RequestException(status::bad_request, outcome.rejection.rejectMessage.empty() ?
			"Rejected by " + outcome.rejection.subscriber.name : outcome.rejection.rejectMessage);
	}
}

bool HookService::complete(LocalSessionId sessionId, int completionId, bool rejected, const json& answer, std::string& error) {
	std::string rejectId, rejectMessage;
	if(rejected) {
		// Throws for a rejection that doesn't say why.
		rejectId = JsonUtil::getField<std::string>("reject_id", answer, false);
		rejectMessage = JsonUtil::getField<std::string>("message", answer, false);
	}

	std::shared_ptr<Pending> p;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = pending.find(completionId);
		if(i != pending.end() && i->second->subscriber.sessionId == sessionId) {
			p = i->second;
		}
	}

	if(!p) {
		error = "No pending hook with ID " + std::to_string(completionId) + " (did the hook time out?)";
		return false;
	}

	std::lock_guard<std::mutex> l(p->mutex);
	if(p->done || p->cancelled) {
		error = "The hook with ID " + std::to_string(completionId) + " has been answered already";
		return false;
	}

	p->answer.subscriber = p->subscriber;
	p->answer.rejected = rejected;
	p->answer.rejectId = rejectId;
	p->answer.rejectMessage = rejectMessage;
	if(!rejected) {
		p->answer.data = answer;
	}
	p->done = true;
	p->cv.notify_all();
	return true;
}

void HookService::stop() {
	running = false;

	std::vector<std::shared_ptr<Pending>> all;
	{
		std::lock_guard<std::mutex> l(mutex);
		for(const auto& p: pending) {
			all.push_back(p.second);
		}
		subscribers.clear();
	}

	for(const auto& p: all) {
		std::lock_guard<std::mutex> l(p->mutex);
		p->cancelled = true;
		p->cv.notify_all();
	}
}

void HookService::start() {
	running = true;
}

}
}
