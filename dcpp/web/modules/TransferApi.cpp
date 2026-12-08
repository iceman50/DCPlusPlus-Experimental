/*
 * Copyright (C) 2011-2024 AirDC++ Project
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
#include <dcpp/web/modules/TransferApi.h>

#include <dcpp/connection/ConnectionManager.h>
#include <dcpp/connection/ThrottleManager.h>
#include <dcpp/connection/socket/Socket.h>
#include <dcpp/hub/ClientManager.h>
#include <dcpp/settings/SettingsManager.h>
#include <dcpp/transfer/download/DownloadManager.h>
#include <dcpp/transfer/upload/UploadManager.h>
#include <dcpp/util/Util.h>
#include <dcpp/web/WebServerManager.h>
#include <dcpp/web/api/CoreCall.h>
#include <dcpp/web/api/Serializer.h>
#include <dcpp/web/api/Session.h>
#include <dcpp/web/modules/FileTypeUtils.h>
#include <dcpp/web/server/Timer.h>
#include <dcpp/web/modules/HubUser.h>
#include <dcpp/web/modules/UserUtils.h>

namespace dcpp {
namespace web {

// ---- TransferUtils -------------------------------------------------------------------------------

const PropertyList TransferUtils::properties = {
	{ PROP_NAME, "name", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_TARGET, "target", TYPE_TEXT, SERIALIZE_TEXT, SORT_TEXT },
	{ PROP_TYPE, "type", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_TEXT },
	{ PROP_DOWNLOAD, "download", TYPE_NUMERIC_OTHER, SERIALIZE_BOOL, SORT_NUMERIC },
	{ PROP_SIZE, "size", TYPE_SIZE, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_STATUS, "status", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_BYTES_TRANSFERRED, "bytes_transferred", TYPE_SIZE, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_USER, "user", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_TIME_STARTED, "time_started", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_SPEED, "speed", TYPE_SPEED, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_SECONDS_LEFT, "seconds_left", TYPE_TIME, SERIALIZE_NUMERIC, SORT_NUMERIC },
	{ PROP_IP, "ip", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_TEXT },
	{ PROP_FLAGS, "flags", TYPE_LIST_TEXT, SERIALIZE_CUSTOM, SORT_CUSTOM },
	{ PROP_SUPPORTS, "supports", TYPE_LIST_TEXT, SERIALIZE_CUSTOM, SORT_NONE },
	{ PROP_ENCRYPTION, "encryption", TYPE_TEXT, SERIALIZE_CUSTOM, SORT_TEXT },
	{ PROP_QUEUE_ID, "queue_file_id", TYPE_NUMERIC_OTHER, SERIALIZE_CUSTOM, SORT_NUMERIC }
};

const PropertyItemHandler<TransferItem::Ptr> TransferUtils::propertyHandler = {
	properties,
	TransferUtils::getStringInfo, TransferUtils::getNumericInfo, TransferUtils::compareItems, TransferUtils::serializeProperty
};

namespace {

std::string nicksOf(const TransferItem::Data& d) {
	if(!d.user) {
		return std::string();
	}
	return UserUtils::joinList(ClientManager::getInstance()->getNicks(d.user->getCID()));
}

std::string joinFlags(const std::vector<std::string>& flags) {
	return UserUtils::joinList(flags);
}

}

std::string TransferUtils::stateKey(TransferItem::State state) {
	switch(state) {
	case TransferItem::STATE_WAITING: return "waiting";
	case TransferItem::STATE_RUNNING: return "running";
	case TransferItem::STATE_FINISHED: return "finished";
	case TransferItem::STATE_FAILED: return "failed";
	}
	return std::string();
}

PropertyIdSet TransferUtils::changedToProperties(int mask) {
	PropertyIdSet ids;
	if(mask & TransferItem::CHANGED_TARGET) { ids.insert(PROP_TARGET); ids.insert(PROP_NAME); }
	if(mask & TransferItem::CHANGED_TYPE) ids.insert(PROP_TYPE);
	if(mask & TransferItem::CHANGED_SIZE) ids.insert(PROP_SIZE);
	if(mask & TransferItem::CHANGED_STATUS) ids.insert(PROP_STATUS);
	if(mask & TransferItem::CHANGED_BYTES) ids.insert(PROP_BYTES_TRANSFERRED);
	if(mask & TransferItem::CHANGED_USER) ids.insert(PROP_USER);
	if(mask & TransferItem::CHANGED_STARTED) ids.insert(PROP_TIME_STARTED);
	if(mask & TransferItem::CHANGED_SPEED) ids.insert(PROP_SPEED);
	if(mask & TransferItem::CHANGED_SECONDS_LEFT) ids.insert(PROP_SECONDS_LEFT);
	if(mask & TransferItem::CHANGED_IP) ids.insert(PROP_IP);
	if(mask & TransferItem::CHANGED_FLAGS) ids.insert(PROP_FLAGS);
	if(mask & TransferItem::CHANGED_ENCRYPTION) ids.insert(PROP_ENCRYPTION);
	return ids;
}

std::string TransferUtils::getStringInfo(const TransferItem::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_NAME: return d->name;
	case PROP_TARGET: return d->target;
	case PROP_TYPE: return FileTypeUtils::getExtension(d->target);
	case PROP_STATUS: return d->status;
	case PROP_IP: return d->ip;
	case PROP_USER: return nicksOf(*d);
	case PROP_ENCRYPTION: return d->encryption;
	default: return std::string();
	}
}

double TransferUtils::getNumericInfo(const TransferItem::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_SIZE: return static_cast<double>(d->size);
	case PROP_DOWNLOAD: return d->download ? 1 : 0;
	case PROP_STATUS: return d->state;
	case PROP_BYTES_TRANSFERRED: return static_cast<double>(d->bytesTransferred);
	case PROP_TIME_STARTED: return static_cast<double>(d->timeStarted);
	case PROP_SPEED: return static_cast<double>(d->speed);
	case PROP_SECONDS_LEFT: return static_cast<double>(d->secondsLeft);
	default: return 0;
	}
}

int TransferUtils::compareItems(const TransferItem::Ptr& a, const TransferItem::Ptr& b, int property) {
	const auto da = a->getData();
	const auto db = b->getData();
	switch(property) {
	case PROP_FLAGS: {
		const auto x = joinFlags(da->flags), y = joinFlags(db->flags);
		return x < y ? -1 : (x > y ? 1 : 0);
	}
	case PROP_USER: {
		if(da->download != db->download) {
			return da->download ? -1 : 1;
		}

		const auto x = nicksOf(*da), y = nicksOf(*db);
		return x < y ? -1 : (x > y ? 1 : 0);
	}
	case PROP_STATUS: {
		if(da->state != db->state) {
			return da->state < db->state ? -1 : 1;
		}

		if(da->state == TransferItem::STATE_RUNNING) {
			const double x = da->size > 0 ? static_cast<double>(da->bytesTransferred) / da->size : 0;
			const double y = db->size > 0 ? static_cast<double>(db->bytesTransferred) / db->size : 0;
			return x < y ? -1 : (x > y ? 1 : 0);
		}

		return da->status < db->status ? -1 : (da->status > db->status ? 1 : 0);
	}
	}
	return 0;
}

json TransferUtils::serializeProperty(const TransferItem::Ptr& item, int property) {
	const auto d = item->getData();
	switch(property) {
	case PROP_IP:
		return d->ip.empty() ? json() : HubUserUtils::serializeIp(d->ip, std::string());
	case PROP_USER:
		return d->user ? UserUtils::serializeHintedUser(d->user, d->hubUrl) : json();
	case PROP_STATUS:
		return { { "id", stateKey(d->state) }, { "str", d->status } };
	case PROP_TYPE:
		if(d->target.empty()) {
			return json();
		}

		if(d->kind == TransferItem::KIND_FILELIST) {
			return { { "id", "file" }, { "content_type", "filelist" }, { "str", d->name } };
		}
		return FileTypeUtils::serializeFileType(d->target);
	case PROP_FLAGS:
		return d->flags;
	case PROP_SUPPORTS:
		return json::array();
	case PROP_ENCRYPTION:
		return d->encryption.empty() ? json() : json({ { "str", d->encryption }, { "trusted", d->trusted } });
	case PROP_QUEUE_ID:
		return json();
	}
	return json();
}

// ---- TransferApi ---------------------------------------------------------------------------------

TransferApi::TransferApi(Session* s) : SubscribableApiModule(s, Access::TRANSFERS), strand(*this),
	view("transfer_view", this, TransferUtils::propertyHandler, [this] { return getService().getItems(); })
{
	createSubscriptions({
		"transfer_statistics",
		"transfer_added",
		"transfer_updated",
		"transfer_removed",

		// These are in transfer_updated events as well.
		"transfer_starting",
		"transfer_completed",
		"transfer_failed"
	});

	handler(Access::TRANSFERS, METHOD_GET, {}, &TransferApi::handleGetTransfers);
	handler(Access::TRANSFERS, METHOD_GET, { Param::number("id_param") }, &TransferApi::handleGetTransfer);

	handler(Access::TRANSFERS, METHOD_POST, { Param::number("id_param"), Param::exact("force") }, &TransferApi::handleForce);
	handler(Access::TRANSFERS, METHOD_POST, { Param::number("id_param"), Param::exact("disconnect") }, &TransferApi::handleDisconnect);

	// The first spelling is the reference API's typo, kept for the clients that use it.
	handler(Access::TRANSFERS, METHOD_GET, { Param::exact("tranferred_bytes") }, &TransferApi::handleGetTransferredBytes);
	handler(Access::TRANSFERS, METHOD_GET, { Param::exact("transferred_bytes") }, &TransferApi::handleGetTransferredBytes);
	handler(Access::TRANSFERS, METHOD_GET, { Param::exact("stats") }, &TransferApi::handleGetStats);

	timer = createTimer([this] { onTimer(); }, 1000);
	timer->start(false);

	getService().addListener(this);
}

TransferApi::~TransferApi() {
	timer->stop(true);
	getService().removeListener(this);
}

TransferService& TransferApi::getService() const noexcept {
	return session->getServer()->getTransfers();
}

json TransferApi::serialize(const TransferItem::Ptr& item) {
	return Serializer::serializeItem(item, TransferUtils::propertyHandler);
}

TransferItem::Ptr TransferApi::getTransfer(ApiRequest& request) const {
	auto item = getService().find(static_cast<uint32_t>(request.getTokenParam()));
	if(!item) {
		throw RequestException(status::not_found, "Transfer " + request.getStringParam("id_param") + " was not found");
	}
	return item;
}

int TransferApi::handleGetTransfers(ApiRequest& request) {
	request.setResponseBody(Serializer::serializeItemList(TransferUtils::propertyHandler, getService().getItems()));
	return status::ok;
}

int TransferApi::handleGetTransfer(ApiRequest& request) {
	request.setResponseBody(serialize(getTransfer(request)));
	return status::ok;
}

int TransferApi::handleGetTransferredBytes(ApiRequest& request) {
	const auto down = static_cast<int64_t>(Socket::getTotalDown());
	const auto up = static_cast<int64_t>(Socket::getTotalUp());
	auto sm = SettingsManager::getInstance();
	request.setResponseBody({
		{ "session_downloaded", down },
		{ "session_uploaded", up },
		{ "start_total_downloaded", sm->get(SettingsManager::TOTAL_DOWNLOAD) - down },
		{ "start_total_uploaded", sm->get(SettingsManager::TOTAL_UPLOAD) - up }
	});
	return status::ok;
}

int TransferApi::handleForce(ApiRequest& request) {
	auto item = getTransfer(request);
	const auto d = item->getData();
	if(!d->download || !d->user) {
		return status::no_content;
	}

	auto user = d->user;
	return answerFromCore(request, [user]() -> json {
		if(auto cm = ConnectionManager::getInstance()) {
			cm->force(user);
		}
		return json();
	});
}

int TransferApi::handleDisconnect(ApiRequest& request) {
	auto item = getTransfer(request);
	const auto d = item->getData();
	if(!d->user) {
		return status::no_content;
	}

	auto user = d->user;
	const auto type = d->download ? CONNECTION_TYPE_DOWNLOAD : CONNECTION_TYPE_UPLOAD;
	return answerFromCore(request, [user, type]() -> json {
		if(auto cm = ConnectionManager::getInstance()) {
			cm->disconnect(user, type);
		}
		return json();
	});
}

int TransferApi::handleGetStats(ApiRequest& request) {
	request.setResponseBody(serializeStats());
	return status::ok;
}

json TransferApi::serializeStats() const {
	const auto queued = session->getServer()->getQueue().getTotals();
	auto um = UploadManager::getInstance();
	auto dm = DownloadManager::getInstance();

	const int uploads = um ? static_cast<int>(um->getUploadCount()) : 0;
	const int downloads = dm ? static_cast<int>(dm->getDownloadCount()) : 0;

	// Show a stopped transfer as no speed instead of a trickle.
	auto resetSpeed = [](int transfers, int64_t speed) {
		return (transfers == 0 && speed < 10 * 1024) || speed < 1024;
	};

	int64_t downSpeed = dm ? dm->getRunningAverage() : 0;
	if(resetSpeed(downloads, downSpeed)) {
		downSpeed = 0;
	}

	int64_t upSpeed = um ? um->getRunningAverage() : 0;
	if(resetSpeed(uploads, upSpeed)) {
		upSpeed = 0;
	}

	return {
		{ "speed_down", downSpeed },
		{ "speed_up", upSpeed },
		{ "limit_down", ThrottleManager::getDownLimit() },
		{ "limit_up", ThrottleManager::getUpLimit() },
		{ "upload_bundles", 0 },
		{ "download_bundles", queued.runningBundles },
		{ "uploads", uploads },
		{ "downloads", downloads },
		{ "queued_bytes", queued.queuedBytes },
		{ "session_downloaded", static_cast<int64_t>(Socket::getTotalDown()) },
		{ "session_uploaded", static_cast<int64_t>(Socket::getTotalUp()) }
	};
}

void TransferApi::onTimer() {
	if(!subscriptionActive("transfer_statistics")) {
		return;
	}

	auto stats = serializeStats();
	if(stats == previousStats) {
		return;
	}

	json changed = json::object();
	for(auto i = stats.begin(); i != stats.end(); ++i) {
		if(previousStats.is_null() || !previousStats.contains(i.key()) || previousStats[i.key()] != i.value()) {
			changed[i.key()] = i.value();
		}
	}
	previousStats = stats;
	send("transfer_statistics", changed);
}

void TransferApi::sendItemEvent(const char* name, const TransferItem::Ptr& item) {
	strand.post([this, name, item] {
		maybeSend(name, [&] { return serialize(item); });
	});
}

void TransferApi::on(TransferServiceListener::Added, const TransferItem::Ptr& item) noexcept {
	strand.post([this, item] {
		view.onItemAdded(item);
		maybeSend("transfer_added", [&] { return serialize(item); });
	});
}

void TransferApi::on(TransferServiceListener::Updated, const TransferItem::Ptr& item, int mask) noexcept {
	strand.post([this, item, mask] {
		const auto ids = TransferUtils::changedToProperties(mask);
		view.onItemUpdated(item, ids);
		maybeSend("transfer_updated", [&] { return Serializer::serializePartialItem(item, TransferUtils::propertyHandler, ids); });
	});
}

void TransferApi::on(TransferServiceListener::Removed, const TransferItem::Ptr& item) noexcept {
	strand.post([this, item] {
		view.onItemRemoved(item);
		maybeSend("transfer_removed", [&] { return serialize(item); });
	});
}

void TransferApi::on(TransferServiceListener::Starting, const TransferItem::Ptr& item) noexcept {
	sendItemEvent("transfer_starting", item);
}

void TransferApi::on(TransferServiceListener::Completed, const TransferItem::Ptr& item) noexcept {
	sendItemEvent("transfer_completed", item);
}

void TransferApi::on(TransferServiceListener::Failed, const TransferItem::Ptr& item) noexcept {
	sendItemEvent("transfer_failed", item);
}

}
}
