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

enum { HAS_BRIEF = 1, HAS_FORMAL = 2, HAS_PARENT = 0x100 };

static void put_brief(letter *self, const member *one, BOOL shortcuts)
{
	const DWORD data = shortcuts ? 0 : one->data[0].size, places = shortcuts || one->group ? 0 : 2 * sizeof(SOCKADDR_IN);
	const DWORD players = shortcuts ? 0 : one->players.count, links = shortcuts ? one->shortcuts.count : 0;
	const WCHAR *const brief = shortcuts ? NULL : one->names[0], *const formal = shortcuts ? NULL : one->names[1];
	const DWORD mask = (brief ? HAS_BRIEF : 0) | (formal ? HAS_FORMAL : 0) | width_of(places) << 2 | width_of(data) << 4 | width_of(players) << 6 |
		(one->parent ? HAS_PARENT : 0) | width_of(links) << 9;
	put_number(self, 16);
	put_number(self, one->flags);
	put_number(self, one->id);
	put_number(self, mask);
	put_number(self, one->flags & IS_SYSTEM ? one->version : one->machine);
	put_text(self, brief);
	put_text(self, formal);
	put_count(self, data);
	put(self, one->data[0].bytes, data);
	put_count(self, places);
	if (places)
		put_places(self, one);
	put_count(self, players);
	put(self, one->players.ids, players * sizeof(DWORD));
	if (one->parent)
		put_number(self, one->parent);
	put_count(self, links);
	put(self, one->shortcuts.ids, links * sizeof(DWORD));
}

void put_about(letter *self, const session *owner)
{
	const DPSESSIONDESC2 *const about = &owner->about;
	const DWORD head[2] = {80, about->dwFlags}, tail[10] = {about->dwMaxPlayers, count_players((session *)owner), 0, 0, about->dwReserved1,
		about->dwReserved2, about->dwUser1, about->dwUser2, about->dwUser3, about->dwUser4};
	put(self, head, sizeof head);
	put(self, &about->guidInstance, sizeof(GUID));
	put(self, &about->guidApplication, sizeof(GUID));
	put(self, tail, sizeof tail);
}

/* In a session of clients and a server, each client only knows the machine of the server and its server player. */
static BOOL goes_along(const session *owner, const member *one, DWORD except)
{
	if (one->awaited || one->id == except || one->machine == except)
		return FALSE;
	return !(owner->about.dwFlags & DPSESSION_CLIENTSERVER) || one->id == DPID_SERVERPLAYER || ((one->flags & IS_SYSTEM) && (one->flags & IS_HOST));
}

void put_roster(letter *self, session *owner, DWORD except)
{
	const BOOL full = (owner->about.dwFlags & DPSESSION_CLIENTSERVER) != 0;
	DWORD counts[3] = {0}, at, kind;
	const member *one;
	start_letter(self, full ? PLAYERS_REPLY : ROSTER);
	at = put_number(self, 0);
	for (kind = 0; kind < 6; ++kind)
		put_number(self, 0);
	set_number(self, at + 16, self->size - HEAD);
	put_about(self, owner);
	set_number(self, at + 20, put_text(self, owner->name));
	set_number(self, at + 24, put_text(self, owner->password));
	set_number(self, at + 8, self->size - HEAD);
	/* Players, then groups, then the groups that have others linked into them. */
	for (kind = 0; kind < (full ? 2 : 3); ++kind)
		for (one = owner->members; one; one = one->next) {
			if (one->group != (kind > 0) || !goes_along(owner, one, except) || (kind == 2 && !one->shortcuts.count))
				continue;
			++counts[kind];
			if (full)
				put_member(self, owner, one);
			else
				put_brief(self, one, kind == 2);
		}
	set_number(self, at, counts[0]);
	set_number(self, at + 4, counts[1]);
	set_number(self, at + 12, counts[2]);
}

/* ---- reading ---- */

const void *part(const received *self, DWORD at, DWORD size) { return size <= self->size && at <= self->size - size ? self->bytes + at : NULL; }

DWORD number(const received *self, DWORD at)
{
	const void *const place = part(self, at, sizeof(DWORD));
	DWORD value = 0;
	if (place)
		memcpy(&value, place, sizeof value);
	return value;
}

/* The bytes of a text with its end, or 0 when it has none. */
static DWORD text_size(const received *self, DWORD at)
{
	DWORD end;
	for (end = at; part(self, end, sizeof(WCHAR)); end += sizeof(WCHAR))
		if (!self->bytes[end] && !self->bytes[end + 1])
			return end + sizeof(WCHAR) - at;
	return 0;
}

WCHAR *text_at(const received *self, DWORD at)
{
	const DWORD size = at ? text_size(self, at) : 0;
	return size ? copy_bytes(self->bytes + at, size) : NULL;
}

BOOL read_about(const received *self, DWORD at, DPSESSIONDESC2 *out)
{
	if (number(self, at) < 80 || !part(self, at, 80))
		return FALSE;
	*out = (DPSESSIONDESC2){sizeof *out, number(self, at + 4)};
	memcpy(&out->guidInstance, self->bytes + at + 8, sizeof(GUID));
	memcpy(&out->guidApplication, self->bytes + at + 24, sizeof(GUID));
	out->dwMaxPlayers = number(self, at + 40);
	out->dwCurrentPlayers = number(self, at + 44);
	out->dwReserved1 = number(self, at + 56);
	out->dwReserved2 = number(self, at + 60);
	out->dwUser1 = number(self, at + 64);
	out->dwUser2 = number(self, at + 68);
	out->dwUser3 = number(self, at + 72);
	out->dwUser4 = number(self, at + 76);
	return TRUE;
}

/* The places of a player; one without an address is on the machine that sent the message. */
static void read_places(member *one, const received *self, DWORD at, DWORD size)
{
	int index;
	if (size < sizeof one->places || !part(self, at, sizeof one->places))
		return;
	memcpy(one->places, self->bytes + at, sizeof one->places);
	for (index = 0; index < 2; ++index) {
		one->places[index].sin_family = AF_INET;
		if (!one->places[index].sin_addr.s_addr)
			one->places[index].sin_addr = self->from.sin_addr;
	}
}

static BOOL read_ids(id_list *list, const received *self, DWORD at, DWORD count)
{
	DWORD index;
	if (count > self->size / sizeof(DWORD) || !part(self, at, count * sizeof(DWORD)))
		return FALSE;
	for (index = 0; index < count; ++index)
		add_id(list, number(self, at + index * sizeof(DWORD)));
	return TRUE;
}

/* The flags that mean something on another machine. */
enum { KEPT_FLAGS = IS_SYSTEM | IS_HOST | IN_GROUP };

member *read_member(const received *self, DWORD *at, BOOL group)
{
	const DWORD start = *at, brief = number(self, start + 12), formal = number(self, start + 16), places = number(self, start + 20);
	const DWORD data = number(self, start + 24), count = number(self, start + 28), fixed = number(self, start + 36), limit = self->size;
	DWORD place = start + fixed;
	member *made;
	if (!part(self, start, 48) || fixed < 48 || fixed > limit || brief > limit || formal > limit || places > limit || data > limit || count > limit ||
		!part(self, start + fixed, brief + formal) || !part(self, start + fixed + brief + formal, places + data) || !(made = make_room(sizeof *made)))
		return NULL;
	made->flags = number(self, start + 4) & KEPT_FLAGS;
	made->id = number(self, start + 8);
	made->machine = made->flags & IS_SYSTEM ? made->id : number(self, start + 32);
	made->version = number(self, start + 40);
	made->parent = number(self, start + 44);
	made->group = group;
	made->born = GetTickCount();
	if (brief)
		made->names[0] = text_at(self, place);
	if (formal)
		made->names[1] = text_at(self, place + brief);
	place += brief + formal;
	read_places(made, self, place, places);
	place += places;
	if (FAILED(set_blob(made->data, self->bytes + place, data)) || !read_ids(&made->players, self, place + data, count)) {
		free_member(made);
		return NULL;
	}
	*at = place + data + count * sizeof(DWORD);
	return made;
}

/* A count of the width the mask of a player says. */
static DWORD read_count(const received *self, DWORD *at, DWORD width)
{
	const DWORD size = (width & 3) == 3 ? 4 : width & 3;
	const void *const place = part(self, *at, size);
	DWORD value = 0;
	if (place && size)
		memcpy(&value, place, size);
	*at += size;
	return value;
}

member *read_brief(const received *self, DWORD *at, BOOL group)
{
	const DWORD start = *at, mask = number(self, start + 12), last = number(self, start + 16);
	DWORD place = start + number(self, start) + sizeof(DWORD), size, name;
	member *made;
	if (number(self, start) < 16 || number(self, start) > self->size || !part(self, start, 20) || !(made = make_room(sizeof *made)))
		return NULL;
	made->flags = number(self, start + 4) & KEPT_FLAGS;
	made->id = number(self, start + 8);
	made->machine = made->flags & IS_SYSTEM ? made->id : last;
	made->version = made->flags & IS_SYSTEM ? last : DIALECT;
	made->group = group;
	made->born = GetTickCount();
	for (name = 0; name < 2; ++name)
		if (mask & (HAS_BRIEF << name)) {
			if (!(size = text_size(self, place)))
				goto wrong;
			made->names[name] = text_at(self, place);
			place += size;
		}
	size = read_count(self, &place, mask >> 4);
	if (!part(self, place, size) || FAILED(set_blob(made->data, self->bytes + place, size)))
		goto wrong;
	place += size;
	size = read_count(self, &place, mask >> 2);
	if (!part(self, place, size))
		goto wrong;
	read_places(made, self, place, size);
	place += size;
	size = read_count(self, &place, mask >> 6);
	if (!read_ids(&made->players, self, place, size))
		goto wrong;
	place += size * sizeof(DWORD);
	if (mask & HAS_PARENT) {
		made->parent = number(self, place);
		place += sizeof(DWORD);
	}
	size = read_count(self, &place, mask >> 9);
	if (!read_ids(&made->shortcuts, self, place, size))
		goto wrong;
	*at = place + size * sizeof(DWORD);
	return made;
wrong:
	free_member(made);
	return NULL;
}
