/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: how somebody comes into a session, [MC-DPL8CS] 2.2.1 and 3.1.5. */
#include "session.h"

/* ---- the one who joins ---- */

void send_hello(session *self, line *to)
{
	char *const url = url_of(&self->here);
	DWORD holes[5], index;
	letter made;
	start_letter(&made, SAYS_HELLO);
	put_number(&made, self->role == IS_CLIENT ? 2 : 4);
	put_number(&made, NET_VERSION);
	for (index = 0; index < 5; ++index)
		holes[index] = put_hole(&made);
	put(&made, &self->wanted.guidInstance, sizeof(GUID));
	put(&made, &self->wanted.guidApplication, sizeof(GUID));
	/* No other addresses are known. */
	put_hole(&made);
	fill_hole(&made, holes[4], url, url ? lstrlenA(url) + 1 : 0);
	fill_hole(&made, holes[3], self->hello, self->hello_size);
	fill_hole(&made, holes[2], self->wanted.pwszPassword, text_size(self->wanted.pwszPassword));
	fill_hole(&made, holes[1], self->data, self->data_size);
	fill_hole(&made, holes[0], self->name, text_size(self->name));
	say(self, to, &made);
	drop_letter(&made);
	give_back(url);
}

static void join_ends(session *self, HRESULT status, const void *reply, DWORD size)
{
	operation *const what = self->joins;
	telling *one;
	if (!what)
		return;
	self->joins = NULL;
	if (self->lobbied)
		IDirectPlay8LobbiedApplication_UpdateStatus(self->lobbied, self->lobby, SUCCEEDED(status) ? DPLSESSION_CONNECTED : DPLSESSION_COULDNOTCONNECT, 0);
	/* The program always hears it, a synchronous call returns the same. */
	if (!what->waits && (one = new_telling(DPN_MSGID_CONNECT_COMPLETE, sizeof one->what.connected))) {
		one->bytes = copy_bytes(reply, size);
		one->what.connected.hAsyncOp = what->handle;
		one->what.connected.pvUserContext = what->context;
		one->what.connected.hResultCode = status;
		one->what.connected.pvApplicationReplyData = one->bytes;
		one->what.connected.dwApplicationReplyDataSize = one->bytes ? size : 0;
		one->what.connected.dpnidLocal = self->own ? self->own->id : 0;
		tell(self, one);
		what->quiet = TRUE;
	}
	end_operation(self, what, status);
}

void join_failed(session *self, HRESULT why, const void *reply, DWORD size)
{
	if (self->state == JOINS)
		self->state = STAYS_ALONE;
	join_ends(self, why, reply, size);
}

static BOOL is_here(const SOCKADDR_IN *there) { return !there->sin_addr.s_addr || (ntohl(there->sin_addr.s_addr) >> 24) == 127; }
