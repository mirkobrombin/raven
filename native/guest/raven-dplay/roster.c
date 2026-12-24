/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: who is in the session. */
#include "dplay_session.h"

member *member_of(session *self, DWORD id)
{
	member *one;
	for (one = self->members; one && one->id != id; one = one->next)
		;
	return one;
}

member *player_of(session *self, DWORD id)
{
	member *const one = member_of(self, id);
	return one && !one->group && !one->awaited ? one : NULL;
}

member *group_of(session *self, DWORD id)
{
	member *const one = member_of(self, id);
	return one && one->group && !one->awaited ? one : NULL;
}

member *add_member(session *self, DWORD id, BOOL group)
{
	member **last, *const made = make_room(sizeof *made);
	if (!made)
		return NULL;
	made->id = id;
	made->group = group;
	made->version = DIALECT;
	made->born = GetTickCount();
	/* They are listed in the order they came. */
	for (last = &self->members; *last; last = &(*last)->next)
		;
	*last = made;
	return made;
}

DWORD count_players(session *self)
{
	const member *one;
	DWORD count = 0;
	for (one = self->members; one; one = one->next)
		count += !one->group && !(one->flags & IS_SYSTEM);
	return count;
}

DWORD fresh_id(session *self)
{
	DWORD index, id;
	const member *one;
	/* The low half is a place no one has, and the high half makes the ID new when a place is used again. */
	for (index = 0; index < 0x10000; ++index) {
		for (one = self->members; one && ((one->id ^ self->about.dwReserved1) & 0xffff) != index; one = one->next)
			;
		if (one)
			continue;
		id = (index | ++self->unique << 16) ^ self->about.dwReserved1;
		if (id > DPID_SERVERPLAYER && id != DPID_UNKNOWN)
			return id;
	}
	return 0;
}

static void tell_out_of_group(session *self, DWORD group, DWORD id, BOOL groups)
{
	const envelope message = {.kind = groups ? DPSYS_DELETEGROUPFROMGROUP : DPSYS_DELETEPLAYERFROMGROUP, .id = group, .other = id};
	notify(self, &message, 0);
}

void tell_created(session *self, const member *one)
{
	const envelope message = {.kind = DPSYS_CREATEPLAYERORGROUP, .type = one->group ? DPPLAYERTYPE_GROUP : DPPLAYERTYPE_PLAYER, .id = one->id,
		.other = one->parent, .count = count_players(self), .flags = shown_flags(one), .names = {one->names[0], one->names[1]}, .data = {one->data[0]}};
	if (!(one->flags & IS_SYSTEM))
		notify(self, &message, one->id);
}
