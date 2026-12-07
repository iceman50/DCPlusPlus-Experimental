/*
 * Copyright (C) 2001-2025 Jacek Sieka, arnetheduck on gmail point com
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

#ifndef DCPLUSPLUS_DCPP_SEARCH_MANAGER_LISTENER_H
#define DCPLUSPLUS_DCPP_SEARCH_MANAGER_LISTENER_H

#include <dcpp/forward.h>

namespace dcpp {

class SearchManagerListener {
public:
	virtual ~SearchManagerListener() { }
	template<int I>	struct X { enum { TYPE = I }; };

	typedef X<0> SR;
	virtual void on(SR, const SearchResultPtr&) noexcept = 0;

	/**
	 * Another user searched the share through an ADC hub. Fired from the thread of the hub, with what the
	 * share found (it may be nothing); the listener must be quick.
	 * @param params the parameters of the search command
	 */
	typedef X<1> IncomingAdcSearch;
	virtual void on(IncomingAdcSearch, const Client*, const OnlineUser&, const StringList& /* params */, const SearchResultList&) noexcept { }
	/** The same for a search of an NMDC hub: the search string ("$" between words), size mode, size and file type. */
	typedef X<2> IncomingNmdcSearch;
	virtual void on(IncomingNmdcSearch, const Client*, const string&, int /* searchType */, int64_t /* size */, int /* fileType */, const SearchResultList&) noexcept { }
};

} // namespace dcpp

#endif // !defined(SEARCH_MANAGER_LISTENER_H)
