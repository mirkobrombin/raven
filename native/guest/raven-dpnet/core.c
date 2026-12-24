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
