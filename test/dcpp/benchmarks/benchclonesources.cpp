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

// Cost of "Skip sources that look like the same user as an existing source" on very large queues.
// DCPP_BENCH_CLONE_ITEMS overrides the item counts, e.g. "250000,500000,1000000".

#include "testbase.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <vector>

#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/connection/http/HttpManager.h>
#include <dcpp/connectivity/ConnectivityManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/filelist/DirectoryListing.h>
#define private public
#include <dcpp/hub/ClientManager.h>
#include <dcpp/hub/NmdcHub.h>
#include <dcpp/queue/QueueManager.h>
#undef private
#include <dcpp/search/SearchManager.h>
#include <dcpp/search/SearchResult.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/transfer/download/DownloadManager.h>
#include <dcpp/transfer/upload/UploadManager.h>
#include <dcpp/util/Util.h>

#ifdef _WIN32
#include <psapi.h>
#endif

using namespace dcpp;

namespace {

using Clock = std::chrono::steady_clock;

double millisecondsSince(Clock::time_point start) {
	return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

size_t workingSetMegabytes() {
#ifdef _WIN32
	PROCESS_MEMORY_COUNTERS counters;
	if(K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) {
		return counters.WorkingSetSize / (1024 * 1024);
	}
#endif
	return 0;
}

TTHValue makeTTH(uint32_t value) {
	uint8_t data[TTHValue::BYTES] = { 0 };
	for(size_t i = 0; i < sizeof(value); ++i) {
		data[i] = static_cast<uint8_t>(value >> (i * 8));
	}
	data[TTHValue::BYTES - 1] = 0x5a;
	return TTHValue(data);
}

UserPtr makeUser(uint32_t id) {
	uint8_t data[CID::SIZE] = { 0 };
	for(size_t i = 0; i < sizeof(id); ++i) {
		data[i] = static_cast<uint8_t>(id >> (i * 8));
	}
	data[CID::SIZE - 1] = 0x77;
	return UserPtr(new User(CID(data)));
}

class TestHub : public NmdcHub {
public:
	explicit TestHub(const string& url) : NmdcHub(url) { }
};

/** Hubs, users and managers, without a network. */
class Environment {
public:
	Environment() {
		const auto base = std::filesystem::temp_directory_path() /
			("dcpp-clone-bench-" + std::to_string(Clock::now().time_since_epoch().count()));
		std::filesystem::create_directories(base);
		path = base.string();
		configPath = path + PATH_SEPARATOR;
		Util::PathsMap paths;
		for(int p = 0; p < Util::PATH_LAST; ++p) {
			paths[static_cast<Util::Paths>(p)] = configPath;
		}
		paths[Util::PATH_NOTEPAD] = configPath + "Notepad.txt";
		Util::initialize(paths);

		SettingsManager::newInstance();
		LogManager::newInstance();
		TimerManager::newInstance();
		ConnectivityManager::newInstance();
		SearchManager::newInstance();
		ClientManager::newInstance();
		HttpManager::newInstance();
		FavoriteManager::newInstance();
		startQueue();
		hub.reset(new TestHub("dchub://bench.example"));
	}

	~Environment() {
		stopQueue();
		ClientManager::getInstance()->getOnlineUsers().clear();
		onlineUsers.clear();
		hub.reset();
		FavoriteManager::getInstance()->shutdown();
		FavoriteManager::deleteInstance();
		HttpManager::getInstance()->shutdown();
		HttpManager::deleteInstance();
		ClientManager::deleteInstance();
		SearchManager::deleteInstance();
		ConnectivityManager::deleteInstance();
		TimerManager::getInstance()->shutdown();
		TimerManager::deleteInstance();
		LogManager::deleteInstance();
		SettingsManager::deleteInstance();
		std::filesystem::remove_all(path);
	}

	void startQueue() {
		QueueManager::newInstance();
		DownloadManager::newInstance();
		UploadManager::newInstance();
		ConnectionManager::newInstance();
	}

	void stopQueue() {
		ConnectionManager::deleteInstance();
		DownloadManager::deleteInstance();
		UploadManager::deleteInstance();
		QueueManager::deleteInstance();
	}

	UserPtr online(uint32_t id, const string& nick, const string& ip, int64_t share) {
		auto user = makeUser(id);
		onlineUsers.emplace_back(new OnlineUser(user, *hub, id));
		auto& identity = onlineUsers.back()->getIdentity();
		identity.setNick(nick);
		identity.setIp4(ip);
		identity.setBytesShared(std::to_string(share));
		ClientManager::getInstance()->getOnlineUsers().emplace(user->getCID(), onlineUsers.back().get());
		return user;
	}

	string target(uint32_t i) const {
		return configPath + "Downloads" PATH_SEPARATOR_STR "Folder " + std::to_string(i / 100) + PATH_SEPARATOR_STR "File " + std::to_string(i) + ".bin";
	}

	string path;
	string configPath;
	std::unique_ptr<TestHub> hub;
	std::vector<std::unique_ptr<OnlineUser>> onlineUsers;
};

struct Population {
	UserPtr common;                 // a source of every queue item
	std::vector<UserPtr> pool;      // the second source of each item
	UserPtr clone;                  // a clone of the common source, same address and a related nick
	UserPtr stranger1, stranger2, stranger3;
};

Population makePopulation(Environment& env) {
	Population p;
	p.common = env.online(1, "[fly]Cool_ABC", "1.2.3.4", 5000000000LL);
	for(uint32_t i = 0; i < 2000; ++i) {
		p.pool.push_back(env.online(100 + i, "Pool" + std::to_string(i), "10." + std::to_string(i / 250) + "." + std::to_string(i % 250) + ".1", 1000 + i));
	}
	p.clone = env.online(50, "[fly]Cool_ABC_R123", "1.2.3.4", 7);
	p.stranger1 = env.online(60, "StrangerOne", "20.0.0.1", 11);
	p.stranger2 = env.online(61, "StrangerTwo", "20.0.0.2", 12);
	p.stranger3 = env.online(62, "StrangerThree", "20.0.0.3", 13);
	return p;
}

/** Every item has the common user and one user of the pool as sources, as a populated queue does. */
void fillQueue(Environment& env, const Population& p, uint32_t items) {
	auto queue = QueueManager::getInstance();
	Lock l(queue->cs);
	for(uint32_t i = 0; i < items; ++i) {
		auto qi = queue->fileQueue.add(env.target(i), 100000000 + i, 0, QueueItem::NORMAL, string(), 1700000000, makeTTH(i + 1));
		queue->addSource(qi, HintedUser(p.common, "dchub://bench.example"), 0);
		queue->addSource(qi, HintedUser(p.pool[i % p.pool.size()], "dchub://bench.example"), 0);
	}
}

std::unique_ptr<DirectoryListing> makeListing(const UserPtr& owner, uint32_t items) {
	std::unique_ptr<DirectoryListing> listing(new DirectoryListing(HintedUser(owner, "dchub://bench.example")));
	auto root = listing->getRoot();
	for(uint32_t i = 0; i < items; ++i) {
		root->files.insert(new DirectoryListing::File(root, "File " + std::to_string(i) + ".bin", 100000000 + i, makeTTH(i + 1)));
	}
	return listing;
}

size_t countSourcesOf(const UserPtr& user) {
	size_t n = 0;
	auto queue = QueueManager::getInstance();
	Lock l(queue->cs);
	for(auto& i: queue->fileQueue.getQueue()) {
		if(i.second->isSource(user)) ++n;
	}
	return n;
}

void report(const char* what, double milliseconds, size_t items) {
	std::cout << "  " << what << ": " << milliseconds << " ms (" << milliseconds * 1000.0 / items << " us per queue item)\n";
}

/** The paths that add one source at a time: a download, a download of a new file, a search result. */
void runSingles(Environment& env, const Population& people, uint32_t items, const char* label, bool expectRefusals) {
	const uint32_t singles = 20000;
	auto queue = QueueManager::getInstance();
	auto start = Clock::now();
	uint32_t refused = 0;
	for(uint32_t i = 0; i < singles; ++i) {
		const auto id = i * (items / singles);
		try {
			queue->add(env.target(id), 100000000 + id, makeTTH(id + 1), HintedUser(people.clone, "dchub://bench.example"));
		} catch(const QueueException&) { ++refused; }
	}
	report((string(label) + ": 20000 single downloads of existing items from the clone").c_str(), millisecondsSince(start), singles);
	EXPECT_EQ(expectRefusals ? singles : 0U, refused);

	start = Clock::now();
	for(uint32_t i = 0; i < singles; ++i) {
		const auto id = items + i;
		queue->add(env.target(id), 4096, makeTTH(id + 1), HintedUser(people.clone, "dchub://bench.example"));
	}
	report((string(label) + ": 20000 downloads of new files (first source, nothing to compare)").c_str(), millisecondsSince(start), singles);

	start = Clock::now();
	for(uint32_t i = 0; i < singles; ++i) {
		const auto id = i * (items / singles);
		SearchResultPtr sr(new SearchResult(HintedUser(people.stranger3, "dchub://bench.example"), SearchResult::TYPE_FILE, 1, 1,
			100000000 + id, "File " + std::to_string(id) + ".bin", "Bench", "127.0.0.1", makeTTH(id + 1), "token", Style()));
		SearchManager::getInstance()->fire(SearchManagerListener::SR(), sr);
	}
	report((string(label) + ": 20000 search results from a non-clone for queued files").c_str(), millisecondsSince(start), singles);
}

void runScale(uint32_t items) {
	std::cout << "\n=== " << items << " queue items, two sources each ===\n";
	Environment env;
	auto people = makePopulation(env);

	// ---- setting ON ----
	SettingsManager::getInstance()->set(SettingsManager::SKIP_CLONE_SOURCES, true);
	auto start = Clock::now();
	fillQueue(env, people, items);
	std::cout << "  build queue (setting on, no probe on this path): " << millisecondsSince(start) << " ms, working set "
		<< workingSetMegabytes() << " MB\n";
	ASSERT_EQ(items, QueueManager::getInstance()->fileQueue.getSize());

	auto cloneList = makeListing(people.clone, items);
	auto strangerList = makeListing(people.stranger1, items);
	auto strangerList2 = makeListing(people.stranger2, items);
	auto strangerList3 = makeListing(people.stranger3, items);
	std::cout << "  four file lists of " << items << " files built, working set " << workingSetMegabytes() << " MB\n";

	// Worst case for the probe: every item matches and every item skips (nothing is changed).
	start = Clock::now();
	auto matched = QueueManager::getInstance()->matchListing(*cloneList);
	const auto skipAll = millisecondsSince(start);
	EXPECT_EQ(0, matched);
	EXPECT_EQ(0U, countSourcesOf(people.clone));
	report("ON : list of a clone matches all items, every item skipped", skipAll, items);

	// Nothing to skip: the probe looks at both sources of every item, then adds the new source.
	start = Clock::now();
	matched = QueueManager::getInstance()->matchListing(*strangerList);
	const auto addOn = millisecondsSince(start);
	EXPECT_EQ(static_cast<int>(items), matched);
	report("ON : list of a non-clone matches all items, every item gets a source", addOn, items);
	const auto workingSetWithThreeSources = workingSetMegabytes();

	// The same again, with the stranger already a source of every item.
	start = Clock::now();
	matched = QueueManager::getInstance()->matchListing(*strangerList);
	report("ON : same list again (every item already has that user)", millisecondsSince(start), items);

	runSingles(env, people, items, "ON ", true);
	std::cout << "  working set at the end: " << workingSetMegabytes() << " MB (three sources per item was "
		<< workingSetWithThreeSources << " MB)" << std::endl;

	// ---- setting OFF on an identical queue ----
	env.stopQueue();
	env.startQueue();
	SettingsManager::getInstance()->set(SettingsManager::SKIP_CLONE_SOURCES, false);
	fillQueue(env, people, items);
	runSingles(env, people, items, "OFF", false);
	start = Clock::now();
	matched = QueueManager::getInstance()->matchListing(*strangerList2);
	const auto addOff = millisecondsSince(start);
	EXPECT_EQ(static_cast<int>(items), matched);
	report("OFF: list of a non-clone matches all items, every item gets a source", addOff, items);

	start = Clock::now();
	matched = QueueManager::getInstance()->matchListing(*cloneList);
	report("OFF: list of the clone matches all items, every item gets a source", millisecondsSince(start), items);
	EXPECT_EQ(static_cast<int>(items), matched);

	// ON again on a fresh queue with the same shape, for an exact comparison with the OFF run above.
	env.stopQueue();
	env.startQueue();
	SettingsManager::getInstance()->set(SettingsManager::SKIP_CLONE_SOURCES, true);
	fillQueue(env, people, items);
	start = Clock::now();
	matched = QueueManager::getInstance()->matchListing(*strangerList3);
	const auto addOnFresh = millisecondsSince(start);
	EXPECT_EQ(static_cast<int>(items), matched);
	report("ON : list of a non-clone matches all items, every item gets a source (fresh queue)", addOnFresh, items);
	std::cout << "  probe overhead on that operation: " << (addOnFresh - addOff) << " ms ("
		<< (addOff > 0 ? (addOnFresh - addOff) * 100.0 / addOff : 0) << " %)\n";
}

}

TEST(benchclonesources, large_queues) {
	std::cout << std::unitbuf;
	std::vector<uint32_t> counts = { 250000, 500000, 1000000 };
	if(const char* env = std::getenv("DCPP_BENCH_CLONE_ITEMS")) {
		counts.clear();
		std::stringstream list(env);
		string item;
		while(std::getline(list, item, ',')) {
			counts.push_back(static_cast<uint32_t>(std::atoi(item.c_str())));
		}
	}
	for(auto items: counts) {
		runScale(items);
	}
}
