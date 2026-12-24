/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the messages of the program, from the moment they are sent until somebody has dealt with them. */
#include "session.h"

/* ---- what arrives ---- */

static parcel **parcel_at(session *self, DPNHANDLE handle)
{
	parcel **link = &self->parcels;
	while (*link && (*link)->handle != handle)
		link = &(*link)->next;
	return link;
}

HRESULT return_parcel(session *self, DPNHANDLE handle)
{
	parcel **const place = parcel_at(self, handle), *const gone = *place;
	if (!gone)
		return DPNERR_INVALIDHANDLE;
	*place = gone->next;
	if (gone->answers) {
		const entry *const from = player_of(self, gone->from);
		if (from && from == self->own)
			processed(self, gone->number, DPN_OK);
		else if (from && from->line) {
			letter made;
			start_letter(&made, IS_PROCESSED);
			put_number(&made, gone->number);
			say(self, from->line, &made);
			drop_letter(&made);
		}
	}
	give_back(gone->bytes);
	give_back(gone);
	return DPN_OK;
}

void drop_parcels(session *self)
{
	while (self->parcels) {
		self->parcels->answers = FALSE;
		return_parcel(self, self->parcels->handle);
	}
}

/* The program may keep the data, and return it later or already have done so. */
static void after_receive(session *self, telling *one, HRESULT answer)
{
	if (answer != DPNSUCCESS_PENDING)
		return_parcel(self, one->what.receive.hBufferHandle);
}

void receive(session *self, entry *from, const void *bytes, DWORD size, DWORD flags, BOOL answers, DWORD number)
{
	telling *const one = from ? new_telling(DPN_MSGID_RECEIVE, sizeof one->what.receive) : NULL;
	parcel *const made = one ? make_room(sizeof *made) : NULL;
	if (made)
		made->bytes = make_room(size ? size : 1);
	if (!made || !made->bytes) {
		give_back(made);
		give_back(one);
		return;
	}
	memcpy(made->bytes, bytes, size);
	if (!++self->last_handle || self->last_handle == INFINITE)
		self->last_handle = 1;
	made->handle = self->last_handle;
	made->from = from->id;
	made->answers = answers;
	made->number = number;
	made->next = self->parcels;
	self->parcels = made;
	one->player = from;
	one->after = after_receive;
	one->what.receive.dpnidSender = from->id;
	one->what.receive.pReceiveData = made->bytes;
	one->what.receive.dwReceiveDataSize = size;
	one->what.receive.hBufferHandle = made->handle;
	one->what.receive.dwReceiveFlags = flags;
	tell(self, one);
}

void line_heard(line *from, const BYTE *bytes, DWORD size, DWORD flags)
{
	session *const self = from->owner;
	const link *const at = from->context;
	if (flags & LINE_USER_1)
		hear_core(self, from, bytes, size);
	else if (at->player && (self->state == PLAYS || self->state == HOSTS))
		receive(self, at->player, bytes, size, (flags & LINE_RELIABLE ? DPNRECEIVE_GUARANTEED : 0) | (flags & LINE_COALESCED ? DPNRECEIVE_COALESCED : 0),
			FALSE, 0);
}

/* ---- what was sent ---- */
