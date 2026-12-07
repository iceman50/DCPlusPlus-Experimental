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

#ifndef DCPLUSPLUS_DCPP_SHARE_MANAGER_LISTENER_H
#define DCPLUSPLUS_DCPP_SHARE_MANAGER_LISTENER_H

#include <dcpp/forward.h>

namespace dcpp {

/** Events of the share. They are fired from whichever thread changed the share (never with the share lock held). */
class ShareManagerListener {
public:
	virtual ~ShareManagerListener() { }
	template<int I> struct X { enum { TYPE = I }; };

	/** A folder was added to the share (its scan may still be pending). */
	typedef X<0> RootAdded;
	/** A folder was removed from the share. */
	typedef X<1> RootRemoved;
	/** A folder's contents were scanned. */
	typedef X<2> RootScanned;
	/** A scan of the share began; the flag says whether it is a full refresh. */
	typedef X<3> RefreshStarted;
	typedef X<4> RefreshCompleted;
	/** The temporary shares (the files shared for a chat) were added to, removed from or expired. */
	typedef X<5> TempSharesChanged;

	virtual void on(RootAdded, const string& /* realPath */) noexcept { }
	virtual void on(RootRemoved, const string& /* realPath */) noexcept { }
	virtual void on(RootScanned, const string& /* realPath */) noexcept { }
	virtual void on(RefreshStarted, bool /* fullRefresh */) noexcept { }
	virtual void on(RefreshCompleted) noexcept { }
	virtual void on(TempSharesChanged) noexcept { }
};

}

#endif
