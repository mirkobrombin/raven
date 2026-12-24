/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: what the machines of a session tell each other, by section 3 of [MC-DPL4CS]. */
#include "dplay_session.h"

enum { PING_EVERY = 35000, PINGS_LEFT_OUT = 8, WAIT_FOR_KNOWN = 15000, WAIT_FOR_AWAITED = 60000, WAIT_FOR_PIECES = 15000, YOUNG = 40000 };
enum { DATAGRAM_PIECE = 1400, STREAM_PIECE = 64000, LARGEST_PARCEL = 64 << 20 };

/* A whole message is no piece of one, and a message that is passed on asks for nothing of the kind. */
static BOOL holds_piece(const void *bytes, DWORD size)
{
	const received what = {bytes, size};
	const WORD command = (WORD)number(&what, 4);
	return number(&what, 0) == SIGNATURE && (command == PIECE || command == SURE_PIECE);
}

static BOOL holds_forward(const void *bytes, DWORD size)
{
	const received what = {bytes, size};
	const WORD command = (WORD)number(&what, 4);
	return number(&what, 0) == SIGNATURE && (command == FORWARD || command == FORWARD_SURELY || command == FORWARDED);
}

/* ---- long messages ---- */

static void put_piece(letter *self, const parcel *whole, DWORD index, DWORD piece, WORD command)
{
	const DWORD at = index * piece, size = min(piece, whole->size - at);
	start_letter(self, command);
	put(self, &whole->id, sizeof whole->id);
	put_number(self, index);
	put_number(self, size);
	put_number(self, at);
	put_number(self, whole->count);
	put_number(self, whole->size);
	put_number(self, 48);
	put(self, whole->bytes + at, size);
}

static void free_parcel(parcel *self)
{
	give_back(self->bytes);
	give_back(self->seen);
	give_back(self);
}

static void drop_parcel(parcel **link)
{
	parcel *const one = *link;
	*link = one->next;
	free_parcel(one);
}

void clear_parcels(session *self)
{
	while (self->parcels)
		drop_parcel(&self->parcels);
	while (self->arriving)
		drop_parcel(&self->arriving);
}

/* A sure one goes piece by piece, the next when the last one arrived; the others go at once. */
static HRESULT send_parcel(session *self, const letter *what, const SOCKADDR_IN *to, BOOL surely)
{
	const DWORD piece = surely ? STREAM_PIECE : DATAGRAM_PIECE;
	parcel **last, *const made = make_room(sizeof *made);
	HRESULT status = DPERR_OUTOFMEMORY;
	letter first;
	if (!made || !(made->bytes = copy_bytes(what->bytes + HEAD, what->size - HEAD))) {
		give_back(made);
		return status;
	}
	CoCreateGuid(&made->id);
	made->place = *to;
	made->size = what->size - HEAD;
	made->count = (made->size + piece - 1) / piece;
	if (surely) {
		for (last = &self->parcels; *last; last = &(*last)->next)
			;
		*last = made;
		put_piece(&first, made, 0, piece, SURE_PIECE);
		return send_letter(self, &first, to, TRUE);
	}
	for (status = DP_OK; made->index < made->count && SUCCEEDED(status); ++made->index) {
		put_piece(&first, made, made->index, piece, PIECE);
		status = send_letter(self, &first, to, FALSE);
	}
	free_parcel(made);
	return status;
}
