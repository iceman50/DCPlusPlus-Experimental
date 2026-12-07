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

#ifndef DCPLUSPLUS_DCPP_WEB_HOOK_SERVICE_H
#define DCPLUSPLUS_DCPP_WEB_HOOK_SERVICE_H

#include <dcpp/web/api/Forward.h>
#include <dcpp/web/api/Json.h>

#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace dcpp {
namespace web {

class WebServerManager;

/**
 * Hooks let a remote client take part in what the client does: when something is about to happen, the
 * client asks the subscribers (by an event on their socket) and waits for each to resolve (let it happen,
 * maybe with changes) or reject (stop it), up to a timeout. A subscriber that doesn't answer in time is
 * skipped, and the client goes on.
 */
class HookService {
public:
	explicit HookService(WebServerManager* server);
	~HookService();

	struct Subscriber {
		std::string hookId;
		/** Chosen by the subscriber; unique within the hook. */
		std::string id;
		std::string name;
		LocalSessionId sessionId = 0;
	};

	struct Answer {
		Subscriber subscriber;
		bool rejected = false;
		std::string rejectId;
		std::string rejectMessage;
		/** What the subscriber sent when it resolved (null for nothing). */
		json data;
	};

	struct Outcome {
		/** Set when a subscriber rejected; the others weren't asked after that. */
		bool rejected = false;
		Answer rejection;
		/** The answers of the subscribers that resolved, in the order they were asked. */
		std::vector<Answer> answers;
	};

	/** @return false when the hook has a subscriber with this id already */
	bool subscribe(const Subscriber& subscriber);
	bool unsubscribe(const std::string& hookId, const std::string& subscriberId, LocalSessionId sessionId);
	std::vector<Subscriber> getSubscribers(const std::string& hookId) const;
	bool hasSubscribers(const std::string& hookId) const;

	/**
	 * Ask the subscribers of the hook. Blocks until all have answered, one has rejected or the time ran out.
	 * Nothing happens (and nothing blocks) for a hook nobody subscribed to.
	 */
	Outcome fire(const std::string& hookId, int timeoutSeconds, const json& data);

	/** Throws a RequestException with the message of the subscriber when it rejected. */
	static void throwIfRejected(const Outcome& outcome);

	/** What a subscriber answers a hook with.
	 * @return false when nothing waits for it (it may have timed out), or it is not that session's */
	bool complete(LocalSessionId sessionId, int completionId, bool rejected, const json& answer, std::string& error);

	/** Wake everything that waits (the server is stopping). */
	void stop();
	/** Allow hooks to be asked again after stop. */
	void start();

private:
	struct Pending {
		Subscriber subscriber;
		bool done = false;
		bool cancelled = false;
		Answer answer;
		std::mutex mutex;
		std::condition_variable cv;
	};

	WebServerManager* const server;
	std::atomic<bool> running { true };
	std::atomic<int> nextCompletion { 1 };
	/** How many calls of fire wait now. */
	std::atomic<int> firing { 0 };

	mutable std::mutex mutex;
	std::map<std::string, std::vector<Subscriber>> subscribers;
	std::map<int, std::shared_ptr<Pending>> pending;
};

}
}

#endif
