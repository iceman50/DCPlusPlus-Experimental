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

#ifndef DCPLUSPLUS_DCPP_WEB_TRANSFER_API_H
#define DCPLUSPLUS_DCPP_WEB_TRANSFER_API_H

#include <dcpp/web/api/AsyncStrand.h>
#include <dcpp/web/api/ListViewController.h>
#include <dcpp/web/modules/TransferService.h>

#include <memory>

namespace dcpp {
namespace web {

class Timer;

/** The properties of transfers in the "transfer_view". */
class TransferUtils {
public:
	static const PropertyList properties;
	static const PropertyItemHandler<TransferItem::Ptr> propertyHandler;

	enum Properties {
		PROP_NAME,
		PROP_TARGET,
		PROP_TYPE,
		PROP_DOWNLOAD,
		PROP_SIZE,
		PROP_STATUS,
		PROP_BYTES_TRANSFERRED,
		PROP_USER,
		PROP_TIME_STARTED,
		PROP_SPEED,
		PROP_SECONDS_LEFT,
		PROP_IP,
		PROP_FLAGS,
		PROP_SUPPORTS,
		PROP_ENCRYPTION,
		PROP_QUEUE_ID,
		PROP_LAST
	};

	static json serializeProperty(const TransferItem::Ptr& item, int property);
	static std::string getStringInfo(const TransferItem::Ptr& item, int property);
	static double getNumericInfo(const TransferItem::Ptr& item, int property);
	static int compareItems(const TransferItem::Ptr& a, const TransferItem::Ptr& b, int property);

	static std::string stateKey(TransferItem::State state);
	static PropertyIdSet changedToProperties(int mask);
};

/** "transfers": the running and waiting up- and downloads. */
class TransferApi : public SubscribableApiModule, private TransferServiceListener {
public:
	explicit TransferApi(Session* session);
	~TransferApi() override;

	static json serialize(const TransferItem::Ptr& item);

private:
	int handleGetTransfers(ApiRequest& request);
	int handleGetTransfer(ApiRequest& request);
	int handleGetTransferredBytes(ApiRequest& request);
	int handleGetStats(ApiRequest& request);
	int handleForce(ApiRequest& request);
	int handleDisconnect(ApiRequest& request);

	TransferItem::Ptr getTransfer(ApiRequest& request) const;
	TransferService& getService() const noexcept;
	json serializeStats() const;
	void onTimer();

	void on(TransferServiceListener::Added, const TransferItem::Ptr& item) noexcept override;
	void on(TransferServiceListener::Updated, const TransferItem::Ptr& item, int mask) noexcept override;
	void on(TransferServiceListener::Removed, const TransferItem::Ptr& item) noexcept override;
	void on(TransferServiceListener::Starting, const TransferItem::Ptr& item) noexcept override;
	void on(TransferServiceListener::Completed, const TransferItem::Ptr& item) noexcept override;
	void on(TransferServiceListener::Failed, const TransferItem::Ptr& item) noexcept override;

	/** Send a one-off event about the item, in order with the others. */
	void sendItemEvent(const char* name, const TransferItem::Ptr& item);

	AsyncStrand strand;
	std::shared_ptr<Timer> timer;
	json previousStats;
	ListViewController<TransferItem::Ptr> view;
};

}
}

#endif
