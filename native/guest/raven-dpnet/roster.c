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
