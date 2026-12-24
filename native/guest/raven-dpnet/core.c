/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: what the machines of a session tell each other, and how it changes the table, [MC-DPL8CS] 2.2 and 3. */
#include "session.h"

/* ---- sending ---- */

void say(session *self, line *to, letter *what)
{
	sending *const made = what->failed || !to ? NULL : make_room(sizeof *made);
	(void)self;
	if (!made)
		return;
	if (!(made->bytes = copy_bytes(what->bytes, what->size))) {
		give_back(made);
		return;
	}
	made->size = what->size;
	made->flags = LINE_RELIABLE | LINE_IN_ORDER | LINE_USER_1;
	made->kind = SENT_CORE;
	send_on_line(to, made, PRIORITY_HIGH);
}

void say_to_all(session *self, letter *what, const entry *except)
{
	entry *one;
	for (one = self->entries; one; one = one->next)
		if (one->line && one != except)
			say(self, one->line, what);
}

BOOL is_hosting(const session *self) { return self->own && self->own == self->host; }

static void say_number(session *self, line *to, DWORD kind, DWORD number)
{
	letter made;
	start_letter(&made, kind);
	put_number(&made, number);
	say(self, to, &made);
	drop_letter(&made);
}

/* ---- the description of the session ---- */

void put_description(const session *self, letter *what, DWORD holes[3])
{
	put_number(what, DESCRIPTION_SIZE);
	put_number(what, self->about.dwFlags);
	put_number(what, self->about.dwMaxPlayers);
	put_number(what, self->about.dwCurrentPlayers);
	holes[0] = put_hole(what);
	holes[1] = put_hole(what);
	put_hole(what);
	holes[2] = put_hole(what);
	put(what, &self->about.guidInstance, sizeof(GUID));
	put(what, &self->about.guidApplication, sizeof(GUID));
}

void fill_description(const session *self, letter *what, const DWORD holes[3], BOOL password)
{
	fill_hole(what, holes[0], self->about.pwszSessionName, text_size(self->about.pwszSessionName));
	if (password && self->about.dwFlags & DPNSESSION_REQUIREPASSWORD)
		fill_hole(what, holes[1], self->about.pwszPassword, text_size(self->about.pwszPassword));
	fill_hole(what, holes[2], self->about.pvApplicationReservedData, self->about.dwApplicationReservedDataSize);
}

BOOL read_description(const view *from, DWORD at, DPN_APPLICATION_DESC *out)
{
	const BYTE *name, *password, *data;
	DWORD name_size, password_size, data_size;
	*out = (DPN_APPLICATION_DESC){.dwSize = sizeof *out};
	if (at > from->size || from->size - at < DESCRIPTION_SIZE || number_at(from, at) != DESCRIPTION_SIZE || !piece_at(from, at + 16, &name, &name_size) ||
		!piece_at(from, at + 24, &password, &password_size) || !piece_at(from, at + 40, &data, &data_size))
		return FALSE;
	out->dwFlags = number_at(from, at + 4);
	out->dwMaxPlayers = number_at(from, at + 8);
	out->dwCurrentPlayers = number_at(from, at + 12);
	memcpy(&out->guidInstance, from->bytes + at + 48, sizeof(GUID));
	memcpy(&out->guidApplication, from->bytes + at + 64, sizeof(GUID));
	out->pwszSessionName = text_of(name, name_size);
	out->pwszPassword = text_of(password, password_size);
	if ((out->pvApplicationReservedData = copy_bytes(data, data_size)))
		out->dwApplicationReservedDataSize = data_size;
	return TRUE;
}

void drop_description(DPN_APPLICATION_DESC *self)
{
	give_back(self->pwszSessionName);
	give_back(self->pwszPassword);
	give_back(self->pvApplicationReservedData);
	*self = (DPN_APPLICATION_DESC){.dwSize = sizeof *self};
}

HRESULT copy_description(DPN_APPLICATION_DESC *out, const DPN_APPLICATION_DESC *from)
{
	DPN_APPLICATION_DESC made = *from;
	made.dwSize = sizeof made;
	made.pvReservedData = NULL;
	made.dwReservedDataSize = 0;
	made.pwszSessionName = copy_text(from->pwszSessionName);
	made.pwszPassword = from->dwFlags & DPNSESSION_REQUIREPASSWORD ? copy_text(from->pwszPassword) : NULL;
	made.pvApplicationReservedData = copy_bytes(from->pvApplicationReservedData, from->dwApplicationReservedDataSize);
	if ((from->pwszSessionName && !made.pwszSessionName) || (from->dwApplicationReservedDataSize && !made.pvApplicationReservedData)) {
		drop_description(&made);
		return DPNERR_OUTOFMEMORY;
	}
	*out = made;
	return DPN_OK;
}

void tell_description(session *self) { tell(self, new_telling(DPN_MSGID_APPLICATION_DESC, 0)); }

/* ---- the host changes the table ---- */

/* The twelve numbers of a player or a group, and the places of its name, its data and its address. */
void put_entry(letter *what, const entry *one, DWORD holes[3])
{
	put_number(what, one->id);
	put_number(what, one->owner);
	put_number(what, one->flags & ~ENTRY_LOCAL);
	put_number(what, one->version);
	put_number(what, 0);
	put_number(what, one->net_version);
	holes[0] = put_hole(what);
	holes[1] = put_hole(what);
	holes[2] = put_hole(what);
}

void issue(session *self, letter *what)
{
	const view made = {what->bytes, what->size};
	if (!what->failed) {
		if (self->role == IS_PEER)
			say_to_all(self, what, NULL);
		take_deed(self, number_at(&made, 0), &made);
	}
	drop_letter(what);
}

void change_group(session *self, DWORD kind, DPNID group, DPNID player, DPNID asker, DWORD context)
{
	letter made;
	start_letter(&made, kind);
	put_number(&made, group);
	if (kind != GROUP_LEFT)
		put_number(&made, player);
	put_number(&made, self->version + 1);
	put_number(&made, 0);
	put_number(&made, asker);
	put_number(&made, context);
	issue(self, &made);
}

void add_group(session *self, DWORD flags, const WCHAR *name, const void *data, DWORD size, DPNID asker, DWORD context)
{
	const entry one = {.id = next_id(self), .owner = asker, .flags = ENTRY_GROUP | (flags & DPNGROUP_AUTODESTRUCT ? ENTRY_AUTODESTRUCT : 0),
		.version = self->version + 1};
	DWORD holes[3];
	letter made;
	start_letter(&made, GROUP_CAME);
	put_number(&made, asker);
	put_number(&made, context);
	put_entry(&made, &one, holes);
	fill_hole(&made, holes[0], name, text_size(name));
	fill_hole(&made, holes[1], data, size);
	issue(self, &made);
}

void change_info(session *self, DPNID id, DWORD which, const WCHAR *name, const void *data, DWORD size, DPNID asker, DWORD context)
{
	const entry *const one = entry_of(self, id);
	DWORD holes[2];
	letter made;
	start_letter(&made, INFO_CHANGED);
	put_number(&made, context);
	put_number(&made, id);
	put_number(&made, self->version + 1);
	put_number(&made, 0);
	put_number(&made, which);
	holes[0] = put_hole(&made);
	holes[1] = put_hole(&made);
	put_number(&made, asker);
	if (which & DPNINFO_NAME)
		fill_hole(&made, holes[0], name, text_size(name));
	if (which & DPNINFO_DATA)
		fill_hole(&made, holes[1], data, size);
	/* Clients only know the server and themselves. */
	if (self->role == IS_SERVER && one == self->own)
		say_to_all(self, &made, NULL);
	else if (self->role == IS_SERVER && one && one->line)
		say(self, one->line, &made);
	issue(self, &made);
}

void player_leaves(session *self, entry *one, DWORD why)
{
	const DPNID id = one->id;
	entry *each = self->entries;
	letter made;
	while (each) {
		if (each->flags & ENTRY_AUTODESTRUCT && each->owner == id) {
			change_group(self, GROUP_LEFT, each->id, 0, 0, 0);
			each = self->entries;
		} else
			each = each->next;
	}
	start_letter(&made, PLAYER_LEFT);
	put_number(&made, id);
	put_number(&made, self->version + 1);
	put_number(&made, 0);
	put_number(&made, why);
	issue(self, &made);
}

void expel(session *self, entry *one, const void *data, DWORD size)
{
	DWORD hole;
	letter made;
	start_letter(&made, SESSION_ENDS);
	hole = put_hole(&made);
	fill_hole(&made, hole, data, size);
	say(self, one->line, &made);
	drop_letter(&made);
	player_leaves(self, one, DPNDESTROYPLAYERREASON_HOSTDESTROYEDPLAYER);
}

/* ---- everybody applies the changes ---- */

static DWORD version_place(DWORD kind)
{
	switch (kind) {
	case PLAYER_CAME: return 16;
	case GROUP_CAME: return 24;
	case PLAYER_IN_GROUP:
	case PLAYER_OUT_OF_GROUP:
	case INFO_CHANGED: return 12;
	default: return 8;
	}
}

static void finish_change(session *self, DPNID asker, DWORD context)
{
	operation *const what = self->own && asker == self->own->id && context ? operation_of(self, context) : NULL;
	if (what && what->kind == DOES_CHANGE)
		end_operation(self, what, DPN_OK);
}

/* Reads the numbers of a player or a group into a new entry of the table. */
entry *take_entry(session *self, const view *what, DWORD at)
{
	const DPNID id = number_at(what, at);
	const BYTE *name, *data, *url;
	DWORD name_size, data_size, url_size;
	WCHAR *text;
	entry *made;
	if (!id || entry_of(self, id) || !piece_at(what, at + 24, &name, &name_size) || !piece_at(what, at + 32, &data, &data_size) ||
		!piece_at(what, at + 40, &url, &url_size) || !(made = add_entry(self, id, number_at(what, at + 8) & ~ENTRY_LOCAL)))
		return NULL;
	made->owner = number_at(what, at + 4);
	made->version = number_at(what, at + 12);
	made->net_version = number_at(what, at + 20);
	text = text_of(name, name_size);
	set_entry(made, DPNINFO_NAME | DPNINFO_DATA, text, data, data_size);
	give_back(text);
	read_url(url, url_size, &made->there);
	return made;
}

static void take_player_left(session *self, const view *what)
{
	entry *const one = player_of(self, number_at(what, 4));
	line *gone;
	if (!one)
		return;
	if (one == self->own) {
		end_session(self, DPNERR_HOSTTERMINATEDSESSION, NULL, 0);
		return;
	}
	gone = one->line;
	tell_player_gone(self, one, number_at(what, 16));
	drop_entry(self, one);
	if (gone)
		end_line(gone);
}

static void take_group(session *self, const view *what)
{
	const DPNID asker = number_at(what, 4);
	const DWORD context = number_at(what, 8);
	entry *const one = take_entry(self, what, 12);
	operation *asked;
	if (!one)
		return;
	one->flags |= ENTRY_GROUP;
	asked = self->own && asker == self->own->id ? operation_of(self, context) : NULL;
	if (asked)
		one->context = asked->group_context;
	tell_group(self, one);
	finish_change(self, asker, context);
}

static void take_group_change(session *self, DWORD kind, const view *what)
{
	entry *const group = group_of(self, number_at(what, 4)), *const player = player_of(self, number_at(what, 8));
	membership *const now = group && player ? membership_of(self, group, player) : NULL;
	if (group && player && kind == PLAYER_IN_GROUP && !now && add_membership(self, group, player))
		tell_membership(self, group, player, TRUE);
	else if (now && kind == PLAYER_OUT_OF_GROUP) {
		drop_membership(self, now);
		tell_membership(self, group, player, FALSE);
	}
	finish_change(self, number_at(what, 20), number_at(what, 24));
}

static void take_info(session *self, const view *what)
{
	entry *const one = entry_of(self, number_at(what, 8));
	const DPNID asker = number_at(what, 40);
	const BYTE *name, *data;
	DWORD name_size, data_size;
	WCHAR *text;
	if (one && piece_at(what, 24, &name, &name_size) && piece_at(what, 32, &data, &data_size)) {
		text = text_of(name, name_size);
		set_entry(one, number_at(what, 20), text, data, data_size);
		give_back(text);
		if (!self->own || asker != self->own->id)
			tell_info(self, one);
	}
	finish_change(self, asker, number_at(what, 4));
}

void take_deed(session *self, DWORD kind, const view *what)
{
	const DWORD version = number_at(what, version_place(kind));
	entry *one;
	if (self->role != IS_CLIENT) {
		/* A new host repeats what somebody may have missed. */
		if ((LONG)(version - self->version) <= 0)
			return;
		self->version = version;
		if (self->role == IS_PEER)
			keep_deed(self, version, what->bytes, what->size);
	}
	switch (kind) {
	case PLAYER_CAME: take_entry(self, what, 4); break;
	case PLAYER_LEFT: take_player_left(self, what); break;
	case CALL_PLAYER:
		if (!is_hosting(self) && (one = player_of(self, number_at(what, 4))) && one != self->own && !one->line)
			call_player(self, one);
		break;
	case GROUP_CAME: take_group(self, what); break;
	case GROUP_LEFT:
		if ((one = group_of(self, number_at(what, 4)))) {
			tell_group_gone(self, one, number_at(what, 16) ? DPNDESTROYGROUPREASON_NORMAL : DPNDESTROYGROUPREASON_AUTODESTRUCTED);
			drop_entry(self, one);
		}
		finish_change(self, number_at(what, 16), number_at(what, 20));
		break;
	case PLAYER_IN_GROUP:
	case PLAYER_OUT_OF_GROUP: take_group_change(self, kind, what); break;
	case INFO_CHANGED: take_info(self, what); break;
	default: break;
	}
	if (self->role == IS_PEER && !(version & 3) && self->host && self->host->line)
		say_number(self, self->host->line, TABLE_VERSION, self->version);
}

/* ---- the end ---- */

static void fail_operations(session *self, deed_kind kind, HRESULT status)
{
	operation *one = self->operations;
	while (one) {
		operation *const next = one->next;
		if (one->kind == kind && one->status != status) {
			one->status = status;
			end_operation(self, one, status);
		}
		one = next;
	}
}

void end_session(session *self, HRESULT why, const void *data, DWORD size)
{
	telling *made;
	entry *one;
	line *each;
	if (self->state != PLAYS && self->state != HOSTS)
		return;
	self->state = LEAVES;
	if ((made = new_telling(DPN_MSGID_TERMINATE_SESSION, sizeof made->what.ends))) {
		made->bytes = copy_bytes(data, size);
		made->what.ends.hResultCode = why;
		made->what.ends.pvTerminateData = made->bytes;
		made->what.ends.dwTerminateDataSize = made->bytes ? size : 0;
		tell(self, made);
	}
	for (one = self->entries; one; one = one->next)
		if (one->flags & ENTRY_GROUP)
			tell_group_gone(self, one, DPNDESTROYGROUPREASON_SESSIONTERMINATED);
		else
			tell_player_gone(self, one, DPNDESTROYPLAYERREASON_SESSIONTERMINATED);
	clear_table(self);
	fail_operations(self, DOES_CHANGE, DPNERR_NOCONNECTION);
	for (each = self->lines; each; each = each->next)
		end_line(each);
	if (self->lobbied)
		IDirectPlay8LobbiedApplication_UpdateStatus(self->lobbied, self->lobby, why == DPNERR_CONNECTIONLOST ? DPLSESSION_DISCONNECTED : DPLSESSION_TERMINATED, 0);
}

void lose_line(session *self, line *gone, HRESULT status)
{
	link *const at = gone->context;
	entry *const one = at ? at->player : NULL;
	break_promises(self, gone, DPNERR_CONNECTIONLOST);
	if (!at)
		return;
	if (at->asks)
		at->asks->line = NULL;
	if (one)
		one->line = NULL;
	at->player = NULL;
	if (at->kind == TO_HOST && self->state == JOINS) {
		join_failed(self, FAILED(at->refusal) ? at->refusal : status == DPN_OK ? DPNERR_NOCONNECTION : status, NULL, 0);
		return;
	}
	if (at->kind == TO_PLAYER && !at->welcomed && self->host && self->host->line)
		say_number(self, self->host->line, CALL_FAILED, at->id);
	if (!one || (self->state != PLAYS && self->state != HOSTS))
		return;
	if (is_hosting(self) && !at->welcomed)
		tell_aborted(self, one->context);
	if (is_hosting(self))
		player_leaves(self, one, status == DPN_OK ? DPNDESTROYPLAYERREASON_NORMAL : DPNDESTROYPLAYERREASON_CONNECTIONLOST);
	else if (one == self->host) {
		if (self->role == IS_PEER && self->about.dwFlags & DPNSESSION_MIGRATE_HOST)
			host_left(self, status == DPN_OK ? DPNDESTROYPLAYERREASON_NORMAL : DPNDESTROYPLAYERREASON_CONNECTIONLOST);
		else
			end_session(self, status == DPN_OK ? DPNERR_HOSTTERMINATEDSESSION : DPNERR_CONNECTIONLOST, NULL, 0);
	} else {
		/* The host says whether this player is gone, or the way between the two of us. */
		one->missing = GetTickCount();
		if (!one->missing)
			one->missing = 1;
	}
	check_move(self);
}

/* ---- what the others say ---- */

/* A peer asks the host for a change. */
static void hear_request(session *self, const entry *from, DWORD kind, const view *what)
{
	const DWORD context = number_at(what, 4);
	const BYTE *name, *data;
	DWORD name_size, data_size;
	const entry *group;
	WCHAR *text;
	switch (kind) {
	case ASKS_NEW_GROUP:
		if (!piece_at(what, 16, &name, &name_size) || !piece_at(what, 24, &data, &data_size))
			return;
		text = text_of(name, name_size);
		add_group(self, number_at(what, 8), text, data, data_size, from->id, context);
		give_back(text);
		return;
	case ASKS_CHANGE:
		if (!piece_at(what, 16, &name, &name_size) || !piece_at(what, 24, &data, &data_size) || !entry_of(self, number_at(what, 8)) ||
			(number_at(what, 8) != from->id && !group_of(self, number_at(what, 8))))
			return;
		text = text_of(name, name_size);
		change_info(self, number_at(what, 8), number_at(what, 12), text, data, data_size, from->id, context);
		give_back(text);
		return;
	default:
		if (!(group = group_of(self, number_at(what, 8))))
			return;
		if (kind == ASKS_END_GROUP)
			change_group(self, GROUP_LEFT, group->id, 0, from->id, context);
		else if (player_of(self, number_at(what, 12)))
			change_group(self, kind == ASKS_JOIN_GROUP ? PLAYER_IN_GROUP : PLAYER_OUT_OF_GROUP, group->id, number_at(what, 12), from->id, context);
		return;
	}
}

static void hear_description(session *self, const view *what)
{
	DPN_APPLICATION_DESC changed;
	if (!read_description(what, 4, &changed))
		return;
	drop_description(&self->about);
	self->about = changed;
	tell_description(self);
}

/* The host asks a player that somebody else lost, and expels whoever lost it when the player still answers. */
static void hear_doubt(session *self, line *from, DWORD kind, const view *what)
{
	entry *one;
	if (kind == ASKS_IF_THERE && is_hosting(self)) {
		if ((one = player_of(self, number_at(what, 8))) && one->line)
			say_number(self, one->line, ARE_YOU_THERE, ((link *)from->context)->player->id);
	} else if (kind == ARE_YOU_THERE)
		say_number(self, from, IS_THERE, number_at(what, 4));
	else if (kind == IS_THERE && is_hosting(self) && (one = player_of(self, number_at(what, 4))) && one != self->own)
		expel(self, one, NULL, 0);
}

static void hear_who(session *self, line *from, const view *what)
{
	link *const at = from->context;
	entry *const one = player_of(self, number_at(what, 4));
	if (at->kind != FROM_SOMEBODY || !one || one->line || one == self->own) {
		end_line(from);
		return;
	}
	at->player = one;
	at->id = one->id;
	one->line = from;
	one->missing = 0;
	tell_player(self, one);
}

void hear_core(session *self, line *from, const BYTE *bytes, DWORD size)
{
	const view what = {bytes, size};
	const DWORD kind = number_at(&what, 0);
	link *const at = from->context;
	const entry *const player = at->player;
	entry *other;
	const BYTE *data;
	DWORD length;
	if (size < 4)
		return;
	switch (kind) {
	case SAYS_HELLO: hear_hello(self, from, &what); return;
	case SAYS_WHO: hear_who(self, from, &what); return;
	case SAYS_WELCOME: hear_welcome(self, from, &what); return;
	case SAYS_NO:
		if (at->kind == TO_HOST && self->state == JOINS) {
			at->refusal = number_at(&what, 4);
			if (!piece_at(&what, 8, &data, &length))
				length = 0;
			join_failed(self, FAILED(at->refusal) ? at->refusal : DPNERR_GENERIC, data, length);
			end_line(from);
		}
		return;
	default: break;
	}
	if (!player)
		return;
	switch (kind) {
	case SAYS_THANKS: hear_thanks(self, from); break;
	case CALL_FAILED:
		/* Somebody whom not all can reach cannot stay. */
		if (is_hosting(self) && (other = player_of(self, number_at(&what, 4))) && other != self->own) {
			say_number(self, other->line, PLAYER_MISSED_YOU, player->id);
			expel(self, other, NULL, 0);
		}
		break;
	case TABLE_VERSION:
	case TABLE_SETTLED:
	case ASKS_FOR_TABLE:
	case SENDS_TABLE:
	case HOST_MOVES:
	case HOST_MOVED: hear_move(self, from, kind, &what); break;
	case SESSION_CHANGED:
		if (player == self->host)
			hear_description(self, &what);
		break;
	case PLAYER_CAME:
	case PLAYER_LEFT:
	case CALL_PLAYER:
	case GROUP_CAME:
	case GROUP_LEFT:
	case PLAYER_IN_GROUP:
	case PLAYER_OUT_OF_GROUP:
	case INFO_CHANGED:
		if (player == self->host)
			take_deed(self, kind, &what);
		break;
	case ASKS_NEW_GROUP:
	case ASKS_JOIN_GROUP:
	case ASKS_LEAVE_GROUP:
	case ASKS_END_GROUP:
	case ASKS_CHANGE:
		if (is_hosting(self) && (self->role == IS_PEER || (kind == ASKS_CHANGE && number_at(&what, 8) == player->id)))
			hear_request(self, player, kind, &what);
		break;
	case SESSION_ENDS:
		if (player == self->host && piece_at(&what, 4, &data, &length))
			end_session(self, DPNERR_HOSTTERMINATEDSESSION, data, length);
		break;
	case ASKS_PROCESSED:
		if (size >= 8)
			receive(self, at->player, bytes + 8, size - 8, DPNRECEIVE_GUARANTEED, TRUE, number_at(&what, 4));
		break;
	case IS_PROCESSED: processed(self, number_at(&what, 4), DPN_OK); break;
	case ASKS_IF_THERE:
	case ARE_YOU_THERE:
	case IS_THERE: hear_doubt(self, from, kind, &what); break;
	default: break;
	}
}
