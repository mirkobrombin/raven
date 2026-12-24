/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: how messages are written and read, by section 2.2 of [MC-DPL4CS]. */
#include "dplay_session.h"

/* ---- writing ---- */

static void *more(letter *self, DWORD size)
{
	void *place;
	if (self->failed)
		return NULL;
	if (self->size + size > self->room) {
		const DWORD room = 2 * (self->size + size) + 256;
		BYTE *const larger = make_room(room);
		if (!larger) {
			self->failed = TRUE;
			return NULL;
		}
		if (self->size)
			memcpy(larger, self->bytes, self->size);
		give_back(self->bytes);
		self->bytes = larger;
		self->room = room;
	}
	place = self->bytes + self->size;
	self->size += size;
	return place;
}

void start_letter(letter *self, WORD command)
{
	*self = (letter){0};
	more(self, HEAD);
	if (command) {
		put_number(self, SIGNATURE);
		put_number(self, command | DIALECT << 16);
	}
}

DWORD put(letter *self, const void *bytes, DWORD size)
{
	const DWORD at = self->size - HEAD;
	void *const place = more(self, size);
	if (place && size)
		memcpy(place, bytes, size);
	return at;
}

DWORD put_number(letter *self, DWORD value) { return put(self, &value, sizeof value); }
DWORD put_text(letter *self, const WCHAR *text) { return text ? put(self, text, (lstrlenW(text) + 1) * sizeof *text) : 0; }

void set_number(letter *self, DWORD at, DWORD value)
{
	if (!self->failed)
		memcpy(self->bytes + HEAD + at, &value, sizeof value);
}

static DWORD size_of_text(const WCHAR *text) { return text ? (lstrlenW(text) + 1) * sizeof *text : 0; }

/* A place of this machine goes without its address, which only the others can tell. */
static void put_places(letter *self, const member *one)
{
	SOCKADDR_IN places[2] = {one->places[0], one->places[1]};
	int index;
	for (index = 0; index < 2; ++index) {
		if ((one->flags & IS_LOCAL) || (ntohl(places[index].sin_addr.s_addr) >> 24) == 127)
			places[index].sin_addr.s_addr = 0;
		places[index].sin_family = AF_INET;
	}
	put(self, places, sizeof places);
}

void put_member(letter *self, const session *owner, const member *one)
{
	const DWORD brief = size_of_text(one->names[0]), formal = size_of_text(one->names[1]), places = one->group ? 0 : 2 * sizeof(SOCKADDR_IN);
	const DWORD count = one->group ? one->players.count : 0;
	const DWORD fixed[12] = {48 + brief + formal + places + one->data[0].size, one->flags, one->id, brief, formal, places, one->data[0].size, count,
		one->machine, 48, one->version, one->parent};
	(void)owner;
	put(self, fixed, sizeof fixed);
	put_text(self, one->names[0]);
	put_text(self, one->names[1]);
	if (places)
		put_places(self, one);
	put(self, one->data[0].bytes, one->data[0].size);
	put(self, one->players.ids, count * sizeof(DWORD));
}

/* How a count is written: 1, 2 or 3 for one, two or four bytes, and 0 for none. */
static DWORD width_of(DWORD value) { return !value ? 0 : value < 0x100 ? 1 : value < 0x10000 ? 2 : 3; }
static void put_count(letter *self, DWORD value)
{
	const DWORD width = width_of(value);
	put(self, &value, width == 3 ? 4 : width);
}
