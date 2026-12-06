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

#include "testbase.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <vector>

#include <dcpp/connection/http/HttpManager.h>
#include <dcpp/connectivity/ConnectivityManager.h>
#include <dcpp/events/LogManager.h>
#include <dcpp/favorites/FavoriteManager.h>
#include <dcpp/transfer/download/DownloadManager.h>
#include <dcpp/transfer/upload/UploadManager.h>
#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/filelist/DirectoryListing.h>
// This follows the private-access pattern used by the connection tests: a hub without a network.
#define private public
#include <dcpp/hub/ClientManager.h>
#include <dcpp/hub/NmdcHub.h>
#include <dcpp/queue/QueueManager.h>
#undef private
#include <dcpp/search/SearchManager.h>
#include <dcpp/search/SearchResult.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/core/timer/TimerManager.h>
#include <dcpp/user/UserFingerprint.h>

using namespace dcpp;

namespace {

UserFingerprint print(const string& ip4, const string& nick, int64_t share, const string& ip6 = string()) {
	UserFingerprint fp;
	fp.known = true;
	fp.ip4 = ip4;
	fp.ip6 = ip6;
	fp.nick = nick;
	fp.share = share;
	return fp;
}

TTHValue makeTTH(uint32_t value) {
	uint8_t data[TTHValue::BYTES] = { 0 };
	for(size_t i = 0; i < sizeof(value); ++i) {
		data[i] = static_cast<uint8_t>(value >> (i * 8));
	}
	return TTHValue(data);
}

class TestHub : public NmdcHub {
public:
	explicit TestHub(const string& url) : NmdcHub(url) { }
};

class CloneSourcesTest : public ::testing::Test {
public:
	void SetUp() override {
		const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
		configPath = (std::filesystem::temp_directory_path() / ("dcpp-clone-sources-test-" + std::to_string(ticks))).string() + PATH_SEPARATOR;

		Util::PathsMap paths;
		for(int path = 0; path < Util::PATH_LAST; ++path) {
			paths[static_cast<Util::Paths>(path)] = configPath;
		}
		paths[Util::PATH_NOTEPAD] = configPath + "Notepad.txt";
		Util::initialize(paths);

		SettingsManager::newInstance();
		SettingsManager::getInstance()->set(SettingsManager::KEEP_LISTS, true);
		LogManager::newInstance();
		TimerManager::newInstance();
		ConnectivityManager::newInstance();
		SearchManager::newInstance();
		ClientManager::newInstance();
		HttpManager::newInstance();
		FavoriteManager::newInstance();
		QueueManager::newInstance();
		DownloadManager::newInstance();
		UploadManager::newInstance();
		ConnectionManager::newInstance();
	}

	void TearDown() override {
		ConnectionManager::deleteInstance();
		DownloadManager::deleteInstance();
		UploadManager::deleteInstance();
		QueueManager::deleteInstance();
		ClientManager::getInstance()->getOnlineUsers().clear();
		onlineUsers.clear();
		hubs.clear();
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
		std::filesystem::remove_all(configPath);
	}

	static UserPtr makeUser(uint8_t id) {
		uint8_t data[CID::SIZE] = { 0 };
		data[0] = id;
		return UserPtr(new User(CID(data)));
	}

	/** Puts the user online on a hub without any network, so that only the queue logic is tested. */
	void online(const UserPtr& user, const string& hub, const string& nick, const string& ip, int64_t share) {
		hubs.emplace_back(new TestHub(hub));
		onlineUsers.emplace_back(new OnlineUser(user, *hubs.back(), static_cast<uint32_t>(onlineUsers.size() + 1)));
		auto& identity = onlineUsers.back()->getIdentity();
		identity.setNick(nick);
		identity.setIp4(ip);
		identity.setBytesShared(std::to_string(share));
		ClientManager::getInstance()->getOnlineUsers().emplace(user->getCID(), onlineUsers.back().get());
	}

	void enable(bool on = true) { SettingsManager::getInstance()->set(SettingsManager::SKIP_CLONE_SOURCES, on); }
	string target(const string& name) const { return configPath + name; }

	size_t sourceCount(const string& file) {
		size_t count = 0;
		QueueManager::getInstance()->lockedOperation([&](const QueueItem::StringMap& items) {
			auto i = items.find(const_cast<string*>(&file));
			if(i != items.end()) count = i->second->getSources().size();
		});
		return count;
	}

	bool isSource(const string& file, const UserPtr& user) {
		bool found = false;
		QueueManager::getInstance()->lockedOperation([&](const QueueItem::StringMap& items) {
			auto i = items.find(const_cast<string*>(&file));
			if(i != items.end()) found = i->second->isSource(user);
		});
		return found;
	}

	string configPath;
	std::vector<std::unique_ptr<TestHub>> hubs;
	std::vector<std::unique_ptr<OnlineUser>> onlineUsers;
};

}

TEST(clonefingerprint, nicks_are_related_when_equal_or_one_holds_the_other)
{
	EXPECT_TRUE(UserFingerprint::nicksRelated("[fly]cool_abc", "[fly]cool_abc"));
	EXPECT_TRUE(UserFingerprint::nicksRelated("[fly]cool_abc", "[fly]cool_abc_r123"));
	EXPECT_TRUE(UserFingerprint::nicksRelated("[fly]cool_abc_r123", "[fly]cool_abc"));
	EXPECT_TRUE(UserFingerprint::nicksRelated("cool_abc", "[fly]cool_abc_r123"));
	EXPECT_TRUE(UserFingerprint::nicksRelated("ab", "ab"));
	EXPECT_FALSE(UserFingerprint::nicksRelated("ab", "abc")); // too short to say anything
	EXPECT_FALSE(UserFingerprint::nicksRelated("alice", "bob"));
	EXPECT_FALSE(UserFingerprint::nicksRelated("", ""));
	EXPECT_FALSE(UserFingerprint::nicksRelated("", "alice"));
}

TEST(clonefingerprint, needs_a_shared_address_and_then_a_nick_or_a_share)
{
	const auto base = print("1.2.3.4", "[fly]cool_abc", 1000);
	EXPECT_TRUE(base.isClone(print("1.2.3.4", "[fly]cool_abc_r123", 5)));
	EXPECT_TRUE(base.isClone(print("1.2.3.4", "somebody", 1000)));
	EXPECT_FALSE(base.isClone(print("1.2.3.4", "somebody", 1001)));
	EXPECT_FALSE(base.isClone(print("1.2.3.5", "[fly]cool_abc", 1000)));
	EXPECT_FALSE(print("1.2.3.4", "a", 0).isClone(print("1.2.3.4", "b", 0))); // an empty share says nothing
	EXPECT_TRUE(print("", "[fly]cool_abc", 1000, "2001:db8::1").isClone(print("", "[fly]cool_abc", 7, "2001:db8::1")));
	EXPECT_FALSE(print("", "x", 1000, "2001:db8::1").isClone(print("", "x", 1000, "2001:db8::2")));
	// an IPv4 and an IPv6 address are not comparable
	EXPECT_FALSE(print("1.2.3.4", "same", 1000).isClone(print("", "same", 1000, "2001:db8::1")));
}

TEST(clonefingerprint, an_unknown_or_addressless_user_is_never_a_clone)
{
	UserFingerprint offline;
	EXPECT_FALSE(offline.hasAddress());
	EXPECT_FALSE(offline.isClone(print("1.2.3.4", "same", 1000)));
	EXPECT_FALSE(print("1.2.3.4", "same", 1000).isClone(offline));
	EXPECT_FALSE(print("", "same", 1000).isClone(print("", "same", 1000)));
}

TEST_F(CloneSourcesTest, getFingerprint_reads_the_hubs_data_and_knows_nobody_offline)
{
	auto user = makeUser(1);
	auto manager = ClientManager::getInstance();
	EXPECT_FALSE(manager->getFingerprint(HintedUser(user, "dchub://one.example")).known);
	EXPECT_FALSE(manager->getFingerprint(HintedUser()).known);
	online(user, "dchub://one.example", "[Fly]Cool_ABC", "1.2.3.4", 12345);
	auto fp = manager->getFingerprint(HintedUser(user, "dchub://one.example"));
	EXPECT_TRUE(fp.known);
	EXPECT_EQ("1.2.3.4", fp.ip4);
	EXPECT_EQ("[fly]cool_abc", fp.nick);
	EXPECT_EQ(12345, fp.share);
	// a stale hint still finds the user, as it does everywhere else
	EXPECT_TRUE(manager->getFingerprint(HintedUser(user, "dchub://elsewhere.example")).known);
}

TEST_F(CloneSourcesTest, the_setting_is_off_by_default_and_changes_nothing_then)
{
	EXPECT_FALSE(SETTING(SKIP_CLONE_SOURCES));
	auto first = makeUser(1), second = makeUser(2);
	online(first, "dchub://one.example", "[fly]Cool_ABC", "1.2.3.4", 1000);
	online(second, "dchub://two.example", "[fly]Cool_ABC_R123", "1.2.3.4", 1000);
	const auto file = target("plain.bin");
	auto queue = QueueManager::getInstance();
	queue->add(file, 4096, makeTTH(1), HintedUser(first, "dchub://one.example"));
	queue->add(file, 4096, makeTTH(1), HintedUser(second, "dchub://two.example"));
	EXPECT_EQ(2U, sourceCount(file));
}

TEST_F(CloneSourcesTest, a_clone_is_not_added_to_a_queue_item_that_has_its_other_identity)
{
	enable();
	auto first = makeUser(1), clone = makeUser(2), stranger = makeUser(3);
	online(first, "dchub://one.example", "[fly]Cool_ABC", "1.2.3.4", 1000);
	online(clone, "dchub://two.example", "[fly]Cool_ABC_R123", "1.2.3.4", 2000);
	online(stranger, "dchub://two.example", "Somebody", "5.6.7.8", 3000);
	const auto file = target("clone.bin");
	auto queue = QueueManager::getInstance();
	queue->add(file, 4096, makeTTH(1), HintedUser(first, "dchub://one.example"));
	EXPECT_THROW(queue->add(file, 4096, makeTTH(1), HintedUser(clone, "dchub://two.example")), QueueException);
	EXPECT_EQ(1U, sourceCount(file));
	EXPECT_FALSE(isSource(file, clone));
	// an unrelated user is still welcome, and the same user twice is still a plain duplicate
	queue->add(file, 4096, makeTTH(1), HintedUser(stranger, "dchub://two.example"));
	EXPECT_EQ(2U, sourceCount(file));
	EXPECT_THROW(queue->add(file, 4096, makeTTH(1), HintedUser(first, "dchub://one.example")), QueueException);
}

TEST_F(CloneSourcesTest, the_same_share_size_at_the_same_address_is_a_clone_even_with_another_nick)
{
	enable();
	auto first = makeUser(1), same = makeUser(2), other = makeUser(3);
	online(first, "dchub://one.example", "Alice", "1.2.3.4", 987654321);
	online(same, "dchub://two.example", "Bob", "1.2.3.4", 987654321);
	online(other, "dchub://two.example", "Carol", "1.2.3.4", 5);
	const auto file = target("share.bin");
	auto queue = QueueManager::getInstance();
	queue->add(file, 4096, makeTTH(1), HintedUser(first, "dchub://one.example"));
	EXPECT_THROW(queue->add(file, 4096, makeTTH(1), HintedUser(same, "dchub://two.example")), QueueException);
	queue->add(file, 4096, makeTTH(1), HintedUser(other, "dchub://two.example")); // same address only
	EXPECT_EQ(2U, sourceCount(file));
}

TEST_F(CloneSourcesTest, a_user_who_is_offline_or_has_no_address_is_never_taken_for_a_clone)
{
	enable();
	auto first = makeUser(1), offline = makeUser(2), unknownAddress = makeUser(3);
	online(first, "dchub://one.example", "Alice", "1.2.3.4", 1000);
	online(unknownAddress, "dchub://two.example", "Alice", "", 1000);
	const auto file = target("offline.bin");
	auto queue = QueueManager::getInstance();
	queue->add(file, 4096, makeTTH(1), HintedUser(first, "dchub://one.example"));
	queue->add(file, 4096, makeTTH(1), HintedUser(offline, "dchub://two.example"));
	queue->add(file, 4096, makeTTH(1), HintedUser(unknownAddress, "dchub://two.example"));
	EXPECT_EQ(3U, sourceCount(file));
}

TEST_F(CloneSourcesTest, an_offline_source_cannot_make_a_new_user_a_clone)
{
	enable();
	auto offline = makeUser(1), fresh = makeUser(2);
	online(fresh, "dchub://two.example", "Alice", "1.2.3.4", 1000);
	const auto file = target("offline-source.bin");
	auto queue = QueueManager::getInstance();
	queue->add(file, 4096, makeTTH(1), HintedUser(offline, "dchub://one.example"));
	queue->add(file, 4096, makeTTH(1), HintedUser(fresh, "dchub://two.example"));
	EXPECT_EQ(2U, sourceCount(file));
}

TEST_F(CloneSourcesTest, viewed_files_and_file_lists_are_never_filtered)
{
	enable();
	auto first = makeUser(1), clone = makeUser(2);
	online(first, "dchub://one.example", "Alice", "1.2.3.4", 1000);
	online(clone, "dchub://two.example", "Alice_2", "1.2.3.4", 1000);
	const auto file = target("view.bin");
	auto queue = QueueManager::getInstance();
	const int view = QueueItem::FLAG_CLIENT_VIEW | QueueItem::FLAG_TEXT;
	queue->add(file, 4096, makeTTH(1), HintedUser(first, "dchub://one.example"), view);
	queue->add(file, 4096, makeTTH(1), HintedUser(clone, "dchub://two.example"), view);
	EXPECT_EQ(2U, sourceCount(file));
}

TEST_F(CloneSourcesTest, a_search_result_from_a_clone_is_ignored_but_other_results_are_taken)
{
	enable();
	SettingsManager::getInstance()->set(SettingsManager::AUTO_SEARCH_AUTO_MATCH, false);
	auto first = makeUser(1), clone = makeUser(2), stranger = makeUser(3);
	online(first, "dchub://one.example", "Alice", "1.2.3.4", 1000);
	online(clone, "dchub://two.example", "Alice_2", "1.2.3.4", 1000);
	online(stranger, "dchub://three.example", "Bob", "9.9.9.9", 77);
	const auto file = target("search.bin");
	auto queue = QueueManager::getInstance();
	queue->add(file, 4096, makeTTH(1), HintedUser(first, "dchub://one.example"));
	const auto result = [&](const UserPtr& user, const string& hub) {
		SearchResultPtr sr(new SearchResult(HintedUser(user, hub), SearchResult::TYPE_FILE, 1, 1, 4096,
			"search.bin", "Test hub", "127.0.0.1", makeTTH(1), "token", Style()));
		SearchManager::getInstance()->fire(SearchManagerListener::SR(), sr);
	};
	result(clone, "dchub://two.example");
	EXPECT_EQ(1U, sourceCount(file));
	result(stranger, "dchub://three.example");
	EXPECT_EQ(2U, sourceCount(file));
}

TEST_F(CloneSourcesTest, matching_a_file_list_skips_clones_and_only_clones)
{
	enable();
	auto first = makeUser(1), clone = makeUser(2), stranger = makeUser(3);
	online(first, "dchub://one.example", "Alice", "1.2.3.4", 1000);
	online(clone, "dchub://two.example", "Alice_2", "1.2.3.4", 1000);
	online(stranger, "dchub://three.example", "Bob", "9.9.9.9", 77);
	const auto both = target("both.bin"), onlyFirst = target("only-first.bin");
	auto queue = QueueManager::getInstance();
	queue->add(both, 4096, makeTTH(1), HintedUser(first, "dchub://one.example"));
	queue->add(onlyFirst, 4096, makeTTH(2), HintedUser(first, "dchub://one.example"));

	const auto list = [&](const UserPtr& user, const string& hub) {
		DirectoryListing listing(HintedUser(user, hub));
		auto root = listing.getRoot();
		root->files.insert(new DirectoryListing::File(root, "both.bin", 4096, makeTTH(1)));
		return queue->matchListing(listing);
	};
	EXPECT_EQ(0, list(clone, "dchub://two.example")); // nothing to download from the clone
	EXPECT_EQ(1U, sourceCount(both));
	EXPECT_FALSE(isSource(both, clone));
	EXPECT_EQ(1, list(stranger, "dchub://three.example"));
	EXPECT_EQ(2U, sourceCount(both));
	EXPECT_TRUE(isSource(both, stranger));
	EXPECT_EQ(1U, sourceCount(onlyFirst));
}

TEST_F(CloneSourcesTest, matching_a_list_without_the_setting_adds_clones_as_before)
{
	auto first = makeUser(1), clone = makeUser(2);
	online(first, "dchub://one.example", "Alice", "1.2.3.4", 1000);
	online(clone, "dchub://two.example", "Alice_2", "1.2.3.4", 1000);
	const auto file = target("plain-list.bin");
	auto queue = QueueManager::getInstance();
	queue->add(file, 4096, makeTTH(1), HintedUser(first, "dchub://one.example"));
	DirectoryListing listing(HintedUser(clone, "dchub://two.example"));
	auto root = listing.getRoot();
	root->files.insert(new DirectoryListing::File(root, "plain-list.bin", 4096, makeTTH(1)));
	EXPECT_EQ(1, queue->matchListing(listing));
	EXPECT_EQ(2U, sourceCount(file));
}

TEST_F(CloneSourcesTest, a_loaded_queue_keeps_its_clones)
{
	auto first = makeUser(1), clone = makeUser(2);
	online(first, "dchub://one.example", "Alice", "1.2.3.4", 1000);
	online(clone, "dchub://two.example", "Alice_2", "1.2.3.4", 1000);
	const auto file = target("saved.bin");
	auto queue = QueueManager::getInstance();
	queue->add(file, 4096, makeTTH(1), HintedUser(first, "dchub://one.example"));
	queue->add(file, 4096, makeTTH(1), HintedUser(clone, "dchub://two.example"));
	ASSERT_EQ(2U, sourceCount(file));
	queue->saveQueue();
	QueueManager::deleteInstance();
	enable();
	QueueManager::newInstance();
	QueueManager::getInstance()->loadQueue([](float) { });
	EXPECT_EQ(2U, sourceCount(file)); // the queue file is the user's own record, never second-guessed
}

TEST_F(CloneSourcesTest, a_clone_is_skipped_for_an_existing_item_found_by_tth_when_duplicates_are_refused)
{
	enable();
	SettingsManager::getInstance()->set(SettingsManager::DONT_DL_ALREADY_QUEUED, true);
	auto first = makeUser(1), clone = makeUser(2), stranger = makeUser(3);
	online(first, "dchub://one.example", "Alice", "1.2.3.4", 1000);
	online(clone, "dchub://two.example", "Alice_2", "1.2.3.4", 1000);
	online(stranger, "dchub://three.example", "Bob", "9.9.9.9", 77);
	const auto file = target("tth.bin");
	auto queue = QueueManager::getInstance();
	queue->add(file, 4096, makeTTH(1), HintedUser(first, "dchub://one.example"));
	EXPECT_THROW(queue->add(target("tth-copy.bin"), 4096, makeTTH(1), HintedUser(clone, "dchub://two.example")), QueueException);
	EXPECT_EQ(1U, sourceCount(file));
	EXPECT_EQ(0U, sourceCount(target("tth-copy.bin")));
	queue->add(target("tth-copy.bin"), 4096, makeTTH(1), HintedUser(stranger, "dchub://three.example"));
	EXPECT_EQ(2U, sourceCount(file)); // the source went to the existing item, as before
}

TEST_F(CloneSourcesTest, a_source_the_user_re_adds_by_hand_is_never_filtered)
{
	auto first = makeUser(1), clone = makeUser(2);
	online(first, "dchub://one.example", "Alice", "1.2.3.4", 1000);
	online(clone, "dchub://two.example", "Alice_2", "1.2.3.4", 1000);
	const auto file = target("readd.bin");
	auto queue = QueueManager::getInstance();
	queue->add(file, 4096, makeTTH(1), HintedUser(first, "dchub://one.example"));
	queue->add(file, 4096, makeTTH(1), HintedUser(clone, "dchub://two.example"));
	queue->removeSource(file, clone, QueueItem::Source::FLAG_REMOVED, false);
	ASSERT_EQ(1U, sourceCount(file));
	enable();
	queue->readd(file, HintedUser(clone, "dchub://two.example"));
	EXPECT_EQ(2U, sourceCount(file));
}

TEST_F(CloneSourcesTest, a_list_is_matched_item_by_item_so_only_items_with_a_clone_are_skipped)
{
	enable();
	// Ten users, three of them clones of the list's owner, queued on 200 files with different pairs.
	auto owner = makeUser(100);
	online(owner, "dchub://list.example", "Owner", "10.0.0.1", 1);
	std::vector<UserPtr> users;
	for(uint8_t i = 0; i < 10; ++i) {
		users.push_back(makeUser(i + 1));
		const bool clone = i < 3;
		online(users.back(), "dchub://other.example", clone ? "Owner_" + std::to_string(i) : "User" + std::to_string(i),
			clone ? "10.0.0.1" : "10.0.1." + std::to_string(i), 1000 + i);
	}
	auto queue = QueueManager::getInstance();
	DirectoryListing listing(HintedUser(owner, "dchub://list.example"));
	auto root = listing.getRoot();
	std::vector<string> files;
	for(uint32_t i = 0; i < 200; ++i) {
		files.push_back(target("many-" + std::to_string(i) + ".bin"));
		queue->add(files.back(), 4096, makeTTH(1000 + i), HintedUser(users[i % 10], "dchub://other.example"));
		queue->add(files.back(), 4096, makeTTH(1000 + i), HintedUser(users[(i * 7 + 3) % 10 == i % 10 ? (i + 1) % 10 : (i * 7 + 3) % 10], "dchub://other.example"));
		root->files.insert(new DirectoryListing::File(root, "many-" + std::to_string(i) + ".bin", 4096, makeTTH(1000 + i)));
	}
	size_t expectedAdded = 0;
	for(uint32_t i = 0; i < 200; ++i) {
		bool hasClone = false;
		for(const auto& user: users) {
			if(isSource(files[i], user) && user != users[0] && user != users[1] && user != users[2]) continue;
			if(isSource(files[i], user)) hasClone = true;
		}
		if(!hasClone) ++expectedAdded;
	}
	queue->matchListing(listing);
	size_t added = 0;
	for(uint32_t i = 0; i < 200; ++i) {
		if(isSource(files[i], owner)) ++added;
	}
	EXPECT_EQ(expectedAdded, added);
	EXPECT_GT(added, 0U);
	EXPECT_LT(added, 200U);
}
