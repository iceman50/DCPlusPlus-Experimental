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
#include <dcpp/web/modules/QueueService.h>

#include <dcpp/queue/QueueManager.h>
#include <dcpp/share/ShareManager.h>
#include <dcpp/transfer/download/Download.h>
#include <dcpp/util/Util.h>
#include <dcpp/util/text/Text.h>

#include <algorithm>

namespace dcpp {
namespace web {

namespace {

/** Files of one folder added within this many seconds of each other are one bundle. */
const int BUNDLE_WINDOW = 10;
/** The finished files kept for the API after the core drops them. */
const size_t MAX_RETAINED = 1000;
/** How long a directory bundle made through the API waits for its files. */
const int ROOT_LIFETIME = 120;

std::string keyOf(const std::string& path) {
	return Text::toLower(path);
}

std::string withSeparator(std::string folder) {
	if(!folder.empty() && folder.back() != PATH_SEPARATOR && folder.back() != '/') {
		folder += PATH_SEPARATOR;
	}
	return folder;
}

int64_t contribution(const QueueFile::Data& d) {
	return d.finished ? 0 : (std::max<int64_t>)(0, d.size - d.downloaded);
}

bool sameSources(const std::vector<HintedUser>& a, const std::vector<HintedUser>& b) {
	if(a.size() != b.size()) {
		return false;
	}
	for(size_t i = 0; i < a.size(); ++i) {
		if(a[i].user != b[i].user || a[i].hint != b[i].hint) {
			return false;
		}
	}
	return true;
}

}

// ---- QueueFile, QueueBundle ----------------------------------------------------------------------

QueueFile::DataPtr QueueFile::getData() const {
	std::lock_guard<std::mutex> l(mutex);
	return data;
}

void QueueFile::setData(const Data& d) {
	auto p = std::make_shared<const Data>(d);
	std::lock_guard<std::mutex> l(mutex);
	data = std::move(p);
}

QueueBundle::DataPtr QueueBundle::getData() const {
	std::lock_guard<std::mutex> l(mutex);
	return data;
}

void QueueBundle::setData(const Data& d) {
	auto p = std::make_shared<const Data>(d);
	std::lock_guard<std::mutex> l(mutex);
	data = std::move(p);
}

// ---- QueueService --------------------------------------------------------------------------------

QueueService::QueueService() { }

QueueService::~QueueService() {
	stop();
}

int QueueService::toApiPriority(QueueItem::Priority priority) noexcept {
	switch(priority) {
	case QueueItem::DEFAULT: return 4;
	case QueueItem::PAUSED: return 1;
	default: return static_cast<int>(priority) + 1;
	}
}

QueueItem::Priority QueueService::fromApiPriority(int apiPriority) noexcept {
	if(apiPriority < 0) {
		return QueueItem::DEFAULT;
	}
	if(apiPriority <= 1) {
		return QueueItem::PAUSED;
	}
	return static_cast<QueueItem::Priority>((std::min)(apiPriority, 6) - 1);
}

bool QueueService::isTracked(const QueueItem* qi) noexcept {
	// File lists and files opened for viewing are not downloads in the API's sense.
	return !qi->isAnySet(QueueItem::FLAG_USER_LIST | QueueItem::FLAG_CLIENT_VIEW | QueueItem::FLAG_TEXT | QueueItem::FLAG_MATCH_QUEUE);
}

void QueueService::read(QueueFile::Data& data, const QueueItem* constItem) {
	// The core's accessors for running downloads aren't const.
	auto qi = const_cast<QueueItem*>(constItem);
	data.target = qi->getTarget();
	data.size = qi->getSize();
	data.tth = qi->getTTH();
	data.priority = toApiPriority(qi->getPriority());
	data.added = qi->getAdded();
	data.finished = qi->isFinished();
	data.running = !data.finished && qi->isRunning();

	int64_t downloaded = qi->getDownloadedBytes();
	int64_t speed = 0;
	if(data.running) {
		for(auto d: qi->getDownloads()) {
			downloaded += d->getPos();
			speed += static_cast<int64_t>(d->getAverageSpeed());
		}
	}

	data.downloaded = data.finished ? data.size : (std::min)(downloaded, data.size);
	data.speed = speed;
	data.secondsLeft = speed > 0 ? (data.size - data.downloaded) / speed : 0;

	auto sources = std::make_shared<std::vector<HintedUser>>();
	for(const auto& s: qi->getSources()) {
		sources->push_back(s.getUser());
	}
	data.sources = sources;
}

void QueueService::deliver(Events& events) {
	for(auto& e: events.items) {
		switch(e.kind) {
		case Events::FILE_ADDED: fire(QueueServiceListener::FileAdded(), e.file); break;
		case Events::FILE_REMOVED: fire(QueueServiceListener::FileRemoved(), e.file); break;
		case Events::FILE_UPDATED: fire(QueueServiceListener::FileUpdated(), e.file, e.mask); break;
		case Events::BUNDLE_ADDED: fire(QueueServiceListener::BundleAdded(), e.bundle); break;
		case Events::BUNDLE_REMOVED: fire(QueueServiceListener::BundleRemoved(), e.bundle); break;
		case Events::BUNDLE_UPDATED: fire(QueueServiceListener::BundleUpdated(), e.bundle, e.mask); break;
		}
	}
}

void QueueService::start() {
	if(running.exchange(true)) {
		return;
	}

	{
		std::lock_guard<std::mutex> l(mutex);
		files.clear();
		byTarget.clear();
		byTTH.clear();
		bundles.clear();
		bundlesByFolder.clear();
		pendingRoots.clear();
		justFinished.clear();
		runningFiles.clear();
		retained.clear();
		queuedBytes = 0;
	}

	if(auto qm = QueueManager::getInstance()) {
		qm->lockedOperation([this, qm](const QueueItem::StringMap& queue) {
			std::vector<QueueItem*> items;
			for(const auto& i: queue) {
				if(isTracked(i.second)) {
					items.push_back(i.second);
				}
			}

			// In the order they were queued, so a folder's files fall into the bundles they were added in.
			std::sort(items.begin(), items.end(), [](const QueueItem* a, const QueueItem* b) {
				if(a->getAdded() != b->getAdded()) {
					return a->getAdded() < b->getAdded();
				}
				return a->getTarget() < b->getTarget();
			});

			Events events;
			{
				std::lock_guard<std::mutex> l(mutex);
				for(auto qi: items) {
					auto file = std::make_shared<QueueFile>(nextFile++);
					QueueFile::Data d;
					read(d, qi);
					file->setData(d);
					addFile(file, events);
				}
			}
			deliver(events);

			qm->addListener(this);
			listening = true;
		});
	}

	if(auto tm = TimerManager::getInstance()) {
		tm->addListener(this);
		timing = true;
	}
}

void QueueService::stop() {
	if(!running.exchange(false)) {
		return;
	}

	if(timing) {
		if(auto tm = TimerManager::getInstance()) {
			tm->removeListener(this);
		}
		timing = false;
	}

	if(listening) {
		if(auto qm = QueueManager::getInstance()) {
			qm->removeListener(this);
		}
		listening = false;
	}
}

std::vector<QueueFile::Ptr> QueueService::getFiles() const {
	std::lock_guard<std::mutex> l(mutex);
	std::vector<QueueFile::Ptr> ret;
	ret.reserve(files.size());
	for(const auto& f: files) {
		ret.push_back(f.second);
	}
	return ret;
}

std::vector<QueueBundle::Ptr> QueueService::getBundles() const {
	std::lock_guard<std::mutex> l(mutex);
	std::vector<QueueBundle::Ptr> ret;
	ret.reserve(bundles.size());
	for(const auto& b: bundles) {
		ret.push_back(b.second.bundle);
	}
	return ret;
}

QueueFile::Ptr QueueService::findFile(uint32_t id) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = files.find(id);
	return i == files.end() ? nullptr : i->second;
}

QueueFile::Ptr QueueService::findFile(const std::string& target) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = byTarget.find(keyOf(target));
	return i == byTarget.end() ? nullptr : i->second;
}

std::vector<QueueFile::Ptr> QueueService::findFiles(const TTHValue& tth) const {
	std::lock_guard<std::mutex> l(mutex);
	std::vector<QueueFile::Ptr> ret;
	for(auto range = byTTH.equal_range(tth); range.first != range.second; ++range.first) {
		ret.push_back(range.first->second);
	}
	return ret;
}

QueueBundle::Ptr QueueService::findBundle(uint32_t id) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = bundles.find(id);
	return i == bundles.end() ? nullptr : i->second.bundle;
}

QueueBundle::Ptr QueueService::getBundleOf(const QueueFile::Ptr& file) const {
	std::lock_guard<std::mutex> l(mutex);
	auto i = bundles.find(file->getData()->bundle);
	return i == bundles.end() ? nullptr : i->second.bundle;
}

std::vector<QueueFile::Ptr> QueueService::getBundleFiles(const QueueBundle::Ptr& bundle) const {
	std::lock_guard<std::mutex> l(mutex);
	std::vector<QueueFile::Ptr> ret;
	auto i = bundles.find(bundle->getToken());
	if(i != bundles.end()) {
		for(const auto& m: i->second.members) {
			ret.push_back(m.second);
		}
	}
	return ret;
}

void QueueService::addBundleRoot(const std::string& folder) {
	const auto root = withSeparator(folder);
	std::lock_guard<std::mutex> l(mutex);
	pendingRoots[keyOf(root)] = { root, time(nullptr) };
}

bool QueueService::forgetRetained(const QueueFile::Ptr& file) {
	Events events;
	{
		std::lock_guard<std::mutex> l(mutex);
		if(!file->getData()->retained || !files.count(file->getToken())) {
			return false;
		}
		removeFile(file, events);
	}
	deliver(events);
	return true;
}

QueueService::Totals QueueService::getTotals() const {
	std::lock_guard<std::mutex> l(mutex);
	Totals t;
	t.queuedBytes = queuedBytes;
	for(const auto& b: bundles) {
		if(b.second.aggregate.running > 0) {
			++t.runningBundles;
		}
	}
	return t;
}

// ---- Bundles ---------------------------------------------------------------------------------------

void QueueService::apply(BundleState& state, const QueueFile::Data* before, const QueueFile::Data* after) {
	auto& a = state.aggregate;
	auto count = [&](const QueueFile::Data& d, int sign) {
		a.size += sign * d.size;
		a.downloaded += sign * d.downloaded;
		a.speed += sign * d.speed;
		a.files += sign;
		a.finished += d.finished ? sign : 0;
		a.running += d.running ? sign : 0;
		if(!d.finished && d.priority >= 0 && d.priority < 8) {
			a.priorityCount[d.priority] += sign;
		}

		for(const auto& s: *d.sources) {
			auto& n = a.users[s.user];
			n += sign;
			if(sign > 0 && n == 1) {
				a.usersChanged = true;
			}
		}
		if(sign < 0) {
			for(auto i = a.users.begin(); i != a.users.end();) {
				if(i->second <= 0) {
					i = a.users.erase(i);
					a.usersChanged = true;
				} else {
					++i;
				}
			}
		}

		const auto folder = keyOf(Util::getFilePath(d.target));
		if(folder != state.root) {
			auto& n = a.directories[folder];
			n += sign;
			if(n <= 0) {
				a.directories.erase(folder);
			}
		}
	};

	if(before) {
		count(*before, -1);
	}
	if(after) {
		count(*after, 1);
		if(a.first == 0 || after->added < a.first) {
			a.first = after->added;
		}
		if(after->added > a.last) {
			a.last = after->added;
		}
		if(after->finished && after->timeFinished > a.lastFinished) {
			a.lastFinished = after->timeFinished;
		}
	}
}

int QueueService::refresh(BundleState& state, bool first) {
	const auto old = state.bundle->getData();
	auto& a = state.aggregate;

	QueueBundle::Data d = *old;
	d.isFile = !state.explicitRoot && a.files <= 1;
	if(d.isFile) {
		std::string target;
		if(!state.members.empty()) {
			target = state.members.begin()->second->getData()->target;
		}
		d.target = target;
		d.name = Util::getFileName(target);
	} else {
		d.target = state.folder;
		auto trimmed = state.folder;
		if(!trimmed.empty()) {
			trimmed.pop_back();
		}
		d.name = Util::getFileName(trimmed);
		if(d.name.empty()) {
			d.name = trimmed;
		}
	}

	d.size = a.size;
	d.files = a.files;
	d.finishedFiles = a.finished;
	d.runningFiles = a.running;
	d.directories = static_cast<int>(a.directories.size());
	d.completed = a.files > 0 && a.finished == a.files;
	if(!d.completed || d.files != old->files) {
		d.shared = false;
	}
	d.added = a.first;
	d.timeFinished = d.completed ? a.lastFinished : 0;

	const int unfinished = a.files - a.finished;
	int priority = old->priority;
	for(int p = 7; p >= 0; --p) {
		if(a.priorityCount[p] > 0) {
			priority = p;
			break;
		}
	}
	d.priority = priority;
	d.paused = unfinished > 0 && a.priorityCount[1] == unfinished;

	d.downloaded = d.completed ? a.size : (std::min)(a.downloaded, a.size);
	d.speed = a.running > 0 ? a.speed : 0;
	d.secondsLeft = d.speed > 0 ? (d.size - d.downloaded) / d.speed : 0;

	if(a.usersChanged || first) {
		auto users = std::make_shared<std::vector<UserPtr>>();
		for(const auto& u: a.users) {
			users->push_back(u.first);
		}
		d.sources = users;
	}

	int mask = 0;
	if(d.name != old->name || d.target != old->target) mask |= QueueBundle::CHANGED_NAME;
	if(d.size != old->size || d.files != old->files || d.directories != old->directories || d.isFile != old->isFile) mask |= QueueBundle::CHANGED_SIZE;
	if(d.priority != old->priority || d.paused != old->paused) mask |= QueueBundle::CHANGED_PRIORITY;
	if(d.completed != old->completed || d.shared != old->shared || d.timeFinished != old->timeFinished || d.finishedFiles != old->finishedFiles) mask |= QueueBundle::CHANGED_STATUS;
	if(a.usersChanged) mask |= QueueBundle::CHANGED_SOURCES;
	if(d.downloaded != old->downloaded || d.speed != old->speed || d.secondsLeft != old->secondsLeft || d.runningFiles != old->runningFiles) mask |= QueueBundle::CHANGED_TICK;
	a.usersChanged = false;

	if(mask || first) {
		state.bundle->setData(d);
	}
	return mask;
}

void QueueService::attach(const QueueFile::Ptr& file, Events& events) {
	auto data = *file->getData();
	const auto folder = Util::getFilePath(data.target);
	const auto targetKey = keyOf(data.target);
	const auto folderKey = keyOf(folder);

	// A directory bundle made through the API claims everything that lands under its folder.
	const auto now = time(nullptr);
	for(auto i = pendingRoots.begin(); i != pendingRoots.end();) {
		if(now - i->second.second > ROOT_LIFETIME) {
			i = pendingRoots.erase(i);
		} else {
			++i;
		}
	}

	BundleState* state = nullptr;
	for(const auto& r: pendingRoots) {
		if(targetKey.compare(0, r.first.size(), r.first) != 0) {
			continue;
		}

		auto& ids = bundlesByFolder[r.first];
		for(auto id: ids) {
			auto& candidate = bundles[id];
			if(candidate.explicitRoot) {
				state = &candidate;
				break;
			}
		}

		if(!state) {
			const auto id = nextBundle++;
			auto& created = bundles[id];
			created.bundle = std::make_shared<QueueBundle>(id);
			created.root = r.first;
			created.explicitRoot = true;
			created.folder = r.second.first;
			ids.push_back(id);
			state = &created;
		}
		break;
	}

	if(!state) {
		auto found = bundlesByFolder.find(folderKey);
		if(found != bundlesByFolder.end()) {
			for(auto i = found->second.rbegin(); i != found->second.rend(); ++i) {
				auto& candidate = bundles[*i];
				if(!candidate.explicitRoot &&
					data.added >= candidate.aggregate.first - BUNDLE_WINDOW && data.added <= candidate.aggregate.last + BUNDLE_WINDOW)
				{
					state = &candidate;
					break;
				}
			}
		}
	}

	bool created = false;
	if(!state) {
		const auto id = nextBundle++;
		auto& fresh = bundles[id];
		fresh.bundle = std::make_shared<QueueBundle>(id);
		fresh.root = folderKey;
		fresh.folder = folder;
		bundlesByFolder[folderKey].push_back(id);
		state = &fresh;
		created = true;
	} else if(state->members.empty()) {
		created = true;
	}

	data.bundle = state->bundle->getToken();
	data.bundleRef = state->bundle;
	file->setData(data);
	state->members[file->getToken()] = file;
	apply(*state, nullptr, &data);
	const auto mask = refresh(*state, created);

	if(created) {
		events.items.push_back({ Events::BUNDLE_ADDED, nullptr, state->bundle, 0 });
	} else if(mask) {
		events.items.push_back({ Events::BUNDLE_UPDATED, nullptr, state->bundle, mask });
	}
}

void QueueService::detach(const QueueFile::Ptr& file, Events& events) {
	auto data = *file->getData();
	auto i = bundles.find(data.bundle);
	if(i == bundles.end()) {
		return;
	}

	auto& state = i->second;
	state.members.erase(file->getToken());
	apply(state, &data, nullptr);

	data.bundle = 0;
	data.bundleRef.reset();
	file->setData(data);

	if(state.members.empty()) {
		auto bundle = state.bundle;
		auto& ids = bundlesByFolder[state.root];
		ids.erase(std::remove(ids.begin(), ids.end(), bundle->getToken()), ids.end());
		if(ids.empty()) {
			bundlesByFolder.erase(state.root);
		}
		bundles.erase(i);
		events.items.push_back({ Events::BUNDLE_REMOVED, nullptr, bundle, 0 });
		return;
	}

	const auto mask = refresh(state, false);
	if(mask) {
		events.items.push_back({ Events::BUNDLE_UPDATED, nullptr, state.bundle, mask });
	}
}

void QueueService::addFile(const QueueFile::Ptr& file, Events& events) {
	const auto d = file->getData();
	files[file->getToken()] = file;
	byTarget[keyOf(d->target)] = file;
	byTTH.emplace(d->tth, file);
	queuedBytes += contribution(*d);
	if(d->running) {
		runningFiles.insert(file->getToken());
	}

	attach(file, events);
	events.items.push_back({ Events::FILE_ADDED, file, nullptr, 0 });
}

void QueueService::removeFile(const QueueFile::Ptr& file, Events& events) {
	const auto d = file->getData();
	events.items.push_back({ Events::FILE_REMOVED, file, nullptr, 0 });
	detach(file, events);

	queuedBytes -= contribution(*d);
	files.erase(file->getToken());
	byTarget.erase(keyOf(d->target));
	for(auto range = byTTH.equal_range(d->tth); range.first != range.second; ++range.first) {
		if(range.first->second == file) {
			byTTH.erase(range.first);
			break;
		}
	}
	justFinished.erase(file->getToken());
	runningFiles.erase(file->getToken());
	retained.erase(std::remove(retained.begin(), retained.end(), file->getToken()), retained.end());
}

void QueueService::changeFile(const QueueFile::Ptr& file, QueueFile::Data data, Events& events) {
	const auto old = file->getData();
	data.bundle = old->bundle;
	data.bundleRef = old->bundleRef;

	int mask = 0;
	if(data.size != old->size) mask |= QueueFile::CHANGED_SIZE;
	if(data.finished != old->finished || data.running != old->running || data.retained != old->retained) mask |= QueueFile::CHANGED_STATUS;
	if(data.timeFinished != old->timeFinished) mask |= QueueFile::CHANGED_FINISHED;
	if(data.priority != old->priority) mask |= QueueFile::CHANGED_PRIORITY;
	if(data.downloaded != old->downloaded || data.speed != old->speed || data.secondsLeft != old->secondsLeft) mask |= QueueFile::CHANGED_BYTES;
	if(!sameSources(*data.sources, *old->sources)) mask |= QueueFile::CHANGED_SOURCES;
	if(!mask) {
		return;
	}

	queuedBytes += contribution(data) - contribution(*old);
	if(data.running) {
		runningFiles.insert(file->getToken());
	} else {
		runningFiles.erase(file->getToken());
	}

	file->setData(data);

	auto i = bundles.find(data.bundle);
	if(i != bundles.end()) {
		apply(i->second, old.get(), &data);
		const auto bundleMask = refresh(i->second, false);
		if(bundleMask) {
			events.items.push_back({ Events::BUNDLE_UPDATED, nullptr, i->second.bundle, bundleMask });
		}
	}

	events.items.push_back({ Events::FILE_UPDATED, file, nullptr, mask });
}

void QueueService::trim(Events& events) {
	while(retained.size() > MAX_RETAINED) {
		auto i = files.find(retained.front());
		if(i == files.end()) {
			retained.erase(retained.begin());
			continue;
		}
		removeFile(i->second, events);
	}
}

// ---- The queue's events -----------------------------------------------------------------------------

void QueueService::on(QueueManagerListener::Added, QueueItem* qi) noexcept {
	if(!isTracked(qi)) {
		return;
	}

	Events events;
	{
		std::lock_guard<std::mutex> l(mutex);
		if(byTarget.count(keyOf(qi->getTarget()))) {
			return;
		}

		auto file = std::make_shared<QueueFile>(nextFile++);
		QueueFile::Data d;
		read(d, qi);
		file->setData(d);
		addFile(file, events);
	}
	deliver(events);
}

void QueueService::on(QueueManagerListener::Finished, QueueItem* qi, const std::string&, int64_t) noexcept {
	if(!isTracked(qi)) {
		return;
	}

	Events events;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = byTarget.find(keyOf(qi->getTarget()));
		if(i == byTarget.end()) {
			return;
		}

		auto file = i->second;
		QueueFile::Data d = *file->getData();
		read(d, qi);
		d.finished = true;
		d.running = false;
		d.downloaded = d.size;
		d.speed = 0;
		d.secondsLeft = 0;
		d.timeFinished = static_cast<time_t>(GET_TIME());
		justFinished.insert(file->getToken());
		changeFile(file, d, events);
	}
	deliver(events);
}

void QueueService::on(QueueManagerListener::Removed, QueueItem* qi) noexcept {
	if(!isTracked(qi)) {
		return;
	}

	Events events;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = byTarget.find(keyOf(qi->getTarget()));
		if(i == byTarget.end()) {
			return;
		}

		auto file = i->second;
		if(justFinished.erase(file->getToken())) {
			// The core forgets a finished file at once (unless it is told to keep them); the API keeps it.
			QueueFile::Data d = *file->getData();
			d.retained = true;
			d.running = false;
			changeFile(file, d, events);
			retained.push_back(file->getToken());
			trim(events);
		} else {
			removeFile(file, events);
		}
	}
	deliver(events);
}

void QueueService::on(QueueManagerListener::Moved, QueueItem* qi, const std::string& oldTarget) noexcept {
	if(!isTracked(qi)) {
		return;
	}

	Events events;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = byTarget.find(keyOf(oldTarget));
		if(i == byTarget.end()) {
			return;
		}

		auto file = i->second;
		const auto before = file->getData();
		detach(file, events);
		byTarget.erase(i);

		QueueFile::Data d = *file->getData();
		read(d, qi);
		d.retained = before->retained;
		d.timeFinished = before->timeFinished;
		file->setData(d);
		byTarget[keyOf(d.target)] = file;
		attach(file, events);

		events.items.push_back({ Events::FILE_UPDATED, file, nullptr, QueueFile::CHANGED_TARGET | QueueFile::CHANGED_BUNDLE });
	}
	deliver(events);
}

void QueueService::on(QueueManagerListener::SourcesUpdated, QueueItem* qi) noexcept {
	on(QueueManagerListener::StatusUpdated(), qi);
}

void QueueService::on(QueueManagerListener::StatusUpdated, QueueItem* qi) noexcept {
	if(!isTracked(qi)) {
		return;
	}

	Events events;
	{
		std::lock_guard<std::mutex> l(mutex);
		auto i = byTarget.find(keyOf(qi->getTarget()));
		if(i == byTarget.end()) {
			return;
		}

		auto file = i->second;
		justFinished.erase(file->getToken());

		QueueFile::Data d = *file->getData();
		const auto wasFinished = d.finished;
		read(d, qi);
		if(d.finished && !wasFinished) {
			d.timeFinished = static_cast<time_t>(GET_TIME());
		}
		changeFile(file, d, events);
	}
	deliver(events);
}

void QueueService::checkShared(Events& events) {
	auto sm = ShareManager::getInstance();
	if(!sm) {
		return;
	}

	typedef std::vector<std::pair<std::string, TTHValue>> Files;
	std::vector<std::pair<uint32_t, Files>> finished;
	{
		std::lock_guard<std::mutex> l(mutex);
		for(const auto& i: bundles) {
			const auto data = i.second.bundle->getData();
			if(!data->completed || data->shared) {
				continue;
			}

			// The share has its own lock, so what to look for is copied first.
			Files list;
			for(const auto& member: i.second.members) {
				const auto file = member.second->getData();
				list.emplace_back(file->target, file->tth);
			}
			finished.emplace_back(i.first, std::move(list));
		}
	}

	for(const auto& i: finished) {
		const bool shared = std::all_of(i.second.begin(), i.second.end(), [sm](const auto& file) {
			return sm->isRealPathShared(file.first) && sm->isTTHShared(file.second);
		});
		if(!shared) {
			continue;
		}

		std::lock_guard<std::mutex> l(mutex);
		auto state = bundles.find(i.first);
		if(state == bundles.end()) {
			continue;
		}

		auto data = *state->second.bundle->getData();
		if(data.completed && !data.shared && data.files == static_cast<int>(i.second.size())) {
			data.shared = true;
			state->second.bundle->setData(data);
			events.items.push_back({ Events::BUNDLE_UPDATED, nullptr, state->second.bundle, QueueBundle::CHANGED_STATUS });
		}
	}
}

void QueueService::on(TimerManagerListener::Second, uint64_t tick) noexcept {
	if(!running) {
		return;
	}

	if(tick - shareChecked >= 3000) {
		shareChecked = tick;
		Events events;
		checkShared(events);
		deliver(events);
	}

	std::vector<uint32_t> tokens;
	{
		std::lock_guard<std::mutex> l(mutex);
		tokens.assign(runningFiles.begin(), runningFiles.end());
	}
	if(tokens.empty()) {
		return;
	}

	auto qm = QueueManager::getInstance();
	if(!qm) {
		return;
	}

	qm->lockedOperation([this, &tokens](const QueueItem::StringMap& queue) {
		Events events;
		{
			std::lock_guard<std::mutex> l(mutex);
			for(auto token: tokens) {
				auto i = files.find(token);
				if(i == files.end()) {
					continue;
				}

				auto file = i->second;
				QueueFile::Data d = *file->getData();
				auto target = d.target;
				auto q = queue.find(&target);
				if(q == queue.end()) {
					continue;
				}

				read(d, q->second);
				changeFile(file, d, events);
			}
		}
		deliver(events);
	});
}

}
}
