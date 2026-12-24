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

static void finish_move(session *self)
{
	letter made;
	entry *one;
	self->moves = FALSE;
	self->state = HOSTS;
	for (one = self->entries; one; one = one->next)
		if (one->line)
			send_missing(self, one);
	/* Others have dropped the old host already, but not the change that says so. */
	start_letter(&made, PLAYER_LEFT);
	put_number(&made, self->old_host);
	put_number(&made, self->version + 1);
	put_number(&made, 0);
	put_number(&made, DPNDESTROYPLAYERREASON_CONNECTIONLOST);
	issue(self, &made);
	for (one = self->entries; one;) {
		const BOOL alone = !(one->flags & ENTRY_GROUP) && one != self->own && !one->line,
			orphan = one->flags & ENTRY_AUTODESTRUCT && one->owner == self->old_host;
		if (alone)
			player_leaves(self, one, DPNDESTROYPLAYERREASON_CONNECTIONLOST);
		else if (orphan)
			change_group(self, GROUP_LEFT, one->id, 0, 0, 0);
		one = alone || orphan ? self->entries : one->next;
	}
	for (one = self->entries; one; one = one->next)
		if (one->line)
			say_numbers(self, one->line, HOST_MOVED, 0, 0);
	tell_moved(self);
	listen_for_queries(self);
}

void check_move(session *self)
{
	entry *one, *newest = NULL;
	if (!self->moves)
		return;
	if (self->table_from && player_of(self, self->table_from) && player_of(self, self->table_from)->line)
		return;
	self->table_from = 0;
	for (one = self->entries; one; one = one->next) {
		if (!one->line)
			continue;
		if (!one->reported)
			return;
		if ((LONG)(one->reported - self->version) > 0 && (!newest || (LONG)(one->reported - newest->reported) > 0))
			newest = one;
	}
	if (newest) {
		self->table_from = newest->id;
		say_numbers(self, newest->line, ASKS_FOR_TABLE, self->version, 0);
	} else
		finish_move(self);
}

/* ---- the others ---- */

static void send_table(session *self, line *to, DWORD version)
{
	const deed *one;
	letter made;
	DWORD count = 0, at;
	for (one = self->deeds; one; one = one->next)
		count += (LONG)(one->version - version) > 0;
	start_letter(&made, SENDS_TABLE);
	put_number(&made, count);
	/* The heads come first, and each names the place of a change without its kind. */
	at = 4 + count * 12;
	for (one = self->deeds; one; one = one->next)
		if ((LONG)(one->version - version) > 0) {
			put_number(&made, one->kind);
			put_number(&made, at);
			put_number(&made, one->size - 4);
			at += one->size - 4;
		}
	for (one = self->deeds; one; one = one->next)
		if ((LONG)(one->version - version) > 0)
			put(&made, one->bytes + 4, one->size - 4);
	say(self, to, &made);
	drop_letter(&made);
}

static void take_table(session *self, const view *what)
{
	const DWORD count = number_at(what, 4);
	DWORD index;
	for (index = 0; index < count && 8 + (index + 1) * 12 <= what->size; ++index) {
		const DWORD kind = number_at(what, 8 + index * 12);
		const BYTE *bytes;
		DWORD size;
		letter made;
		view one;
		if (!piece_at(what, 12 + index * 12, &bytes, &size))
			break;
		start_letter(&made, kind);
		put(&made, bytes, size);
		one = (view){made.bytes, made.size};
		if (!made.failed)
			take_deed(self, kind, &one);
		drop_letter(&made);
	}
	self->table_from = 0;
	/* Whoever has not sent everything is not asked twice. */
	for (entry *one = self->entries; one; one = one->next)
		if (one->reported && (LONG)(one->reported - self->version) > 0)
			one->reported = self->version;
	check_move(self);
}

/* What all have is needed by no next host. */
static void settle_versions(session *self)
{
	DWORD oldest = self->version;
	entry *one;
	letter made;
	for (one = self->entries; one; one = one->next)
		if (one->line && (LONG)(one->reported - oldest) < 0)
			oldest = one->reported;
	if ((LONG)(oldest - self->settled) <= 0)
		return;
	self->settled = oldest;
	start_letter(&made, TABLE_SETTLED);
	put_number(&made, oldest);
	put_number(&made, 0);
	say_to_all(self, &made, NULL);
	drop_letter(&made);
	drop_deeds(self, oldest);
}

static void hear_new_host(session *self, line *from, const view *what)
{
	entry *const next = ((link *)from->context)->player;
	if (number_at(what, 8) != next->id || self->role != IS_PEER || next == self->host || self->moves)
		goto answer;
	if (self->host) {
		entry *const old = self->host;
		line *const gone = old->line;
		self->old_host = old->id;
		tell_player_gone(self, old, DPNDESTROYPLAYERREASON_CONNECTIONLOST);
		drop_entry(self, old);
		if (gone)
			end_line(gone);
	}
	self->host = next;
answer:
	if (next != self->host)
		return;
	next->flags |= ENTRY_HOST;
	say_numbers(self, from, TABLE_VERSION, self->version, 0);
}

void hear_move(session *self, line *from, DWORD kind, const view *what)
{
	entry *const who = ((link *)from->context)->player;
	const DWORD version = number_at(what, 4);
	if (kind == TABLE_VERSION && self->own == self->host) {
		who->reported = version;
		if (self->moves)
			check_move(self);
		else
			settle_versions(self);
	} else if (kind == HOST_MOVES)
		hear_new_host(self, from, what);
	else if (kind == SENDS_TABLE && self->moves && who->id == self->table_from)
		take_table(self, what);
	else if (who != self->host)
		return;
	else if (kind == TABLE_SETTLED)
		drop_deeds(self, version);
	else if (kind == ASKS_FOR_TABLE)
		send_table(self, from, version);
	else if (kind == HOST_MOVED)
		tell_moved(self);
}

void tend_table(session *self, DWORD now, DWORD *wait)
{
	entry *one;
	if (self->moves) {
		if ((LONG)(now - self->moves_by) >= 0) {
			for (one = self->entries; one; one = one->next)
				if (one->line && !one->reported)
					one->reported = self->version;
			self->table_from = 0;
			self->moves_by = now + MOVE_PATIENCE;
			check_move(self);
		} else if (self->moves_by - now < *wait)
			*wait = self->moves_by - now;
	}
	for (one = self->entries; one; one = one->next) {
		if (!one->missing || !self->host || !self->host->line)
			continue;
		if (now - one->missing >= DOUBT_PAUSE) {
			one->missing = 0;
			say_numbers(self, self->host->line, ASKS_IF_THERE, 0, one->id);
		} else if (DOUBT_PAUSE - (now - one->missing) < *wait)
			*wait = DOUBT_PAUSE - (now - one->missing);
	}
}
