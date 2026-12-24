/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the way of a session from a host that left to the next one, and what the players do to be ready for it, [MC-DPL8CS] 2.2.2 and 3.2.5. */
#include "session.h"

/* How long the host has to say that a player is gone, and the players to say what they know. */
enum { DOUBT_PAUSE = 2000, MOVE_PATIENCE = 8000 };

static void say_numbers(session *self, line *to, DWORD kind, DWORD first, DWORD second)
{
	letter made;
	start_letter(&made, kind);
	put_number(&made, first);
	put_number(&made, second);
	say(self, to, &made);
	drop_letter(&made);
}

static void tell_moved(session *self)
{
	telling *const one = new_telling(DPN_MSGID_HOST_MIGRATE, sizeof one->what.moved);
	if (!one)
		return;
	one->player = self->host;
	one->what.moved.dpnidNewHost = self->host->id;
	tell(self, one);
	if (self->lobbied)
		IDirectPlay8LobbiedApplication_UpdateStatus(self->lobbied, self->lobby, is_hosting(self) ? DPLSESSION_HOSTMIGRATEDHERE : DPLSESSION_HOSTMIGRATED, 0);
}

static void begin_move(session *self)
{
	entry *one;
	self->own->flags |= ENTRY_HOST;
	self->moves = TRUE;
	self->table_from = 0;
	self->moves_by = GetTickCount() + MOVE_PATIENCE;
	for (one = self->entries; one; one = one->next) {
		one->reported = 0;
		if (one->line)
			say_numbers(self, one->line, HOST_MOVES, self->old_host, self->own->id);
	}
	check_move(self);
}

void host_left(session *self, DWORD why)
{
	entry *const old = self->host;
	entry *one, *next = NULL;
	for (one = self->entries; one; one = one->next)
		if (one != old && one->flags & ENTRY_PEER && !(one->flags & ENTRY_GROUP) && (!next || (LONG)(one->version - next->version) < 0))
			next = one;
	self->old_host = old->id;
	tell_player_gone(self, old, why);
	drop_entry(self, old);
	self->host = next;
	if (!next)
		end_session(self, DPNERR_CONNECTIONLOST, NULL, 0);
	else if (next == self->own)
		begin_move(self);
}

/* ---- the new host learns what it missed, and says what others missed ---- */

static void send_missing(session *self, entry *to)
{
	const deed *one;
	for (one = self->deeds; one; one = one->next)
		if ((LONG)(one->version - to->reported) > 0) {
			letter made = {0};
			put(&made, one->bytes, one->size);
			say(self, to->line, &made);
			drop_letter(&made);
		}
}
