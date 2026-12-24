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
