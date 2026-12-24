/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the table of the players and groups of a session, and its changes for whoever hosts next, [MC-DPL8CS] 2.2.6. */
#include "session.h"

/* ---- players and groups ---- */

/* The place in the table, the version that made it, and the start of the session's identity over both, [MC-DPL8CS] 2.2.7. */
DPNID next_id(session *self)
{
	const DWORD secret = self->about.guidInstance.Data1;
	DWORD place = 1;
	const entry *one = self->entries;
	while (one) {
		if (((one->id ^ secret) & 0xfffff) == place) {
			++place;
			one = self->entries;
		} else
			one = one->next;
	}
	return (place | (self->version & 0xfff) << 20) ^ secret;
}

entry *entry_of(session *self, DPNID id)
{
	entry *one = self->entries;
	while (one && one->id != id)
		one = one->next;
	return id ? one : NULL;
}

entry *player_of(session *self, DPNID id)
{
	entry *const one = entry_of(self, id);
	return one && !(one->flags & ENTRY_GROUP) ? one : NULL;
}

entry *group_of(session *self, DPNID id)
{
	entry *const one = entry_of(self, id);
	return one && (one->flags & ENTRY_GROUP) ? one : NULL;
}

entry *add_entry(session *self, DPNID id, DWORD flags)
{
	entry **link = &self->entries, *const made = make_room(sizeof *made);
	if (!made)
		return NULL;
	made->id = id;
	made->flags = flags;
	while (*link)
		link = &(*link)->next;
	*link = made;
	return made;
}

HRESULT set_entry(entry *self, DWORD which, const WCHAR *name, const void *data, DWORD size)
{
	WCHAR *const text = which & DPNINFO_NAME && name && *name ? copy_text(name) : NULL;
	BYTE *const bytes = which & DPNINFO_DATA && size ? copy_bytes(data, size) : NULL;
	if ((which & DPNINFO_NAME && name && *name && !text) || (which & DPNINFO_DATA && size && !bytes)) {
		give_back(text);
		give_back(bytes);
		return DPNERR_OUTOFMEMORY;
	}
	if (which & DPNINFO_NAME) {
		give_back(self->name);
		self->name = text;
	}
	if (which & DPNINFO_DATA) {
		give_back(self->data);
		self->data = bytes;
		self->data_size = size;
	}
	return DPN_OK;
}

static void free_entry(entry *gone)
{
	give_back(gone->name);
	give_back(gone->data);
	give_back(gone);
}

static void free_told(session *self, telling *one, HRESULT answer)
{
	(void)self, (void)answer;
	free_entry(one->player ? one->player : one->group);
	one->player = one->group = NULL;
}

/* Takes it out of the table. It lives on until the program has heard all that is about it. */
void drop_entry(session *self, entry *gone)
{
	entry **place = &self->entries;
	membership *one = self->memberships;
	telling *last;
	while (one) {
		membership *const next = one->next;
		if (one->group == gone || one->player == gone)
			drop_membership(self, one);
		one = next;
	}
	while (*place && *place != gone)
		place = &(*place)->next;
	if (*place)
		*place = gone->next;
	if (gone->line)
		((link *)gone->line->context)->player = NULL;
	gone->line = NULL;
	if (self->own == gone)
		self->own = NULL;
	if (self->host == gone)
		self->host = NULL;
	if ((last = new_telling(0, 0))) {
		last->player = gone;
		last->after = free_told;
		tell(self, last);
	}
}

/* ---- who is in a group ---- */

membership *membership_of(session *self, const entry *group, const entry *player)
{
	membership *one = self->memberships;
	while (one && (one->group != group || one->player != player))
		one = one->next;
	return one;
}

BOOL add_membership(session *self, entry *group, entry *player)
{
	membership *const made = make_room(sizeof *made);
	if (!made)
		return FALSE;
	*made = (membership){self->memberships, group, player, self->version};
	self->memberships = made;
	return TRUE;
}

void drop_membership(session *self, membership *gone)
{
	membership **link = &self->memberships;
	while (*link && *link != gone)
		link = &(*link)->next;
	if (*link)
		*link = gone->next;
	give_back(gone);
}

DWORD count_players(const session *self)
{
	const entry *one;
	DWORD count = 0;
	for (one = self->entries; one; one = one->next)
		count += !(one->flags & ENTRY_GROUP);
	return count;
}

/* ---- the changes ---- */

void keep_deed(session *self, DWORD version, const BYTE *bytes, DWORD size)
{
	deed **link = &self->deeds, *const made = make_room(sizeof *made + size);
	if (!made)
		return;
	made->version = version;
	memcpy(&made->kind, bytes, sizeof made->kind);
	made->size = size;
	memcpy(made->bytes, bytes, size);
	while (*link)
		link = &(*link)->next;
	*link = made;
}

void drop_deeds(session *self, DWORD before)
{
	while (self->deeds && (LONG)(self->deeds->version - before) < 0) {
		deed *const gone = self->deeds;
		self->deeds = gone->next;
		give_back(gone);
	}
}

void clear_table(session *self)
{
	while (self->deeds)
		drop_deeds(self, self->deeds->version + 1);
	while (self->entries)
		drop_entry(self, self->entries);
	self->version = self->settled = 0;
}

/* ---- what the program hears ---- */

/* Clients hear of nobody but the server, and only what it says. */
void tell_player(session *self, entry *one)
{
	telling *made;
	if (one->shown || self->role == IS_CLIENT || !(made = new_telling(DPN_MSGID_CREATE_PLAYER, sizeof made->what.new_player)))
		return;
	one->shown = TRUE;
	made->player = one;
	made->what.new_player.dpnidPlayer = one->id;
	tell(self, made);
}

void tell_player_gone(session *self, entry *one, DWORD why)
{
	telling *made;
	if (!one->shown || !(made = new_telling(DPN_MSGID_DESTROY_PLAYER, sizeof made->what.player_gone)))
		return;
	one->shown = FALSE;
	made->player = one;
	made->what.player_gone.dpnidPlayer = one->id;
	made->what.player_gone.dwReason = why;
	tell(self, made);
}

void tell_group(session *self, entry *one)
{
	telling *made;
	if (one->shown || !(made = new_telling(DPN_MSGID_CREATE_GROUP, sizeof made->what.new_group)))
		return;
	one->shown = TRUE;
	made->group = one;
	made->player = player_of(self, one->owner);
	made->what.new_group.dpnidGroup = one->id;
	made->what.new_group.dpnidOwner = one->owner;
	tell(self, made);
}

void tell_group_gone(session *self, entry *one, DWORD why)
{
	telling *made;
	if (!one->shown || !(made = new_telling(DPN_MSGID_DESTROY_GROUP, sizeof made->what.group_gone)))
		return;
	one->shown = FALSE;
	made->group = one;
	made->what.group_gone.dpnidGroup = one->id;
	made->what.group_gone.dwReason = why;
	tell(self, made);
}

void tell_membership(session *self, entry *group, entry *player, BOOL joined)
{
	telling *const made = new_telling(joined ? DPN_MSGID_ADD_PLAYER_TO_GROUP : DPN_MSGID_REMOVE_PLAYER_FROM_GROUP, sizeof made->what.add);
	if (!made)
		return;
	made->group = group;
	made->player = player;
	made->what.add.dpnidGroup = group->id;
	made->what.add.dpnidPlayer = player->id;
	tell(self, made);
}

void tell_info(session *self, entry *one)
{
	const BOOL group = (one->flags & ENTRY_GROUP) != 0;
	telling *const made = new_telling(group ? DPN_MSGID_GROUP_INFO : one->flags & ENTRY_SERVER ? DPN_MSGID_SERVER_INFO : one->flags & ENTRY_CLIENT ?
		DPN_MSGID_CLIENT_INFO : DPN_MSGID_PEER_INFO, sizeof made->what.info);
	if (!made)
		return;
	if (group)
		made->group = one;
	else
		made->player = one;
	made->what.info.dpnidGroup = one->id;
	tell(self, made);
}
