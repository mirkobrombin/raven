/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: the messages that wait for the players of this machine. */
#include "dplay_session.h"

static void free_envelope(envelope *self)
{
	give_back(self->names[0]);
	give_back(self->names[1]);
	give_back(self->data[0].bytes);
	give_back(self->data[1].bytes);
	give_back(self);
}

HRESULT deliver(session *self, const envelope *like, DWORD to)
{
	member *const player = player_of(self, to);
	envelope *made;
	int index;
	if (!player || !(player->flags & IS_LOCAL))
		return DPERR_INVALIDPLAYER;
	if (!(made = make_room(sizeof *made)))
		return DPERR_OUTOFMEMORY;
	*made = *like;
	made->next = NULL;
	made->to = to;
	for (index = 0; index < 2; ++index) {
		made->names[index] = copy_text(like->names[index]);
		made->data[index] = (blob){0};
		set_blob(made->data + index, like->data[index].bytes, like->data[index].size);
	}
	*self->last = made;
	self->last = &made->next;
	if (player->rings)
		SetEvent(player->rings);
	return DP_OK;
}

void notify(session *self, const envelope *like, DWORD except)
{
	const member *one;
	for (one = self->members; one; one = one->next)
		if (!one->group && !one->awaited && one->id != except && (one->flags & (IS_LOCAL | IS_SYSTEM)) == IS_LOCAL)
			deliver(self, like, one->id);
}

static void take_out(session *self, envelope **link)
{
	envelope *const one = *link;
	if (!(*link = one->next))
		self->last = link;
	free_envelope(one);
}

void clear_inbox(session *self, DWORD to)
{
	envelope **link = &self->inbox;
	while (*link)
		if (!to || (*link)->to == to)
			take_out(self, link);
		else
			link = &(*link)->next;
}

/* ---- the form a program reads ---- */

void *lay_session(sheet *self, const DPSESSIONDESC2 *about, const WCHAR *name, const WCHAR *password, BOOL narrow)
{
	DPSESSIONDESC2 made = *about, *const place = lay(self, NULL, sizeof made);
	made.dwSize = sizeof made;
	made.lpszSessionName = lay_text(self, name, narrow);
	made.lpszPassword = lay_text(self, password, narrow);
	if (place)
		*place = made;
	return place;
}

static DPNAME lay_name(sheet *self, WCHAR *const names[2], BOOL narrow)
{
	DPNAME made = {sizeof made};
	made.lpszShortName = lay_text(self, names[0], narrow);
	made.lpszLongName = lay_text(self, names[1], narrow);
	return made;
}

/* The structure goes first, and what it points at behind it. */
#define LAY(type, ...) \
	do { \
		type *const place = lay(self, NULL, sizeof *place); \
		const type made = {__VA_ARGS__}; \
		if (place) \
			*place = made; \
	} while (0)
