/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: addresses, as the parts and the URL that a program sees, [MC-DPL8CS] 2.2.8. */
#include "session.h"

typedef struct part {
	struct part *next;
	WCHAR *name;
	BYTE *data;
	DWORD size, type;
} part;

typedef struct {
	IDirectPlay8Address face;
	IDirectPlay8AddressIP ip;
	LONG references;
	CRITICAL_SECTION lock;
	part *parts;
	BYTE *user;
	DWORD user_size;
} address;

static IDirectPlay8AddressVtbl address_table;
static IDirectPlay8AddressIPVtbl ip_table;

static address *of(IDirectPlay8Address *face) { return CONTAINING_RECORD(face, address, face); }
static address *of_ip(IDirectPlay8AddressIP *face) { return CONTAINING_RECORD(face, address, ip); }

/* ---- the parts ---- */

static part **find(address *self, const WCHAR *name)
{
	part **link = &self->parts;
	while (*link && lstrcmpiW((*link)->name, name))
		link = &(*link)->next;
	return link;
}

static void drop_part(part **link)
{
	part *const gone = *link;
	*link = gone->next;
	give_back(gone->name);
	give_back(gone->data);
	give_back(gone);
}

static void clear(address *self)
{
	while (self->parts)
		drop_part(&self->parts);
	give_back(self->user);
	self->user = NULL;
	self->user_size = 0;
}

/* The provider comes first, and the others in the order they were added. */
static HRESULT add(address *self, const WCHAR *name, const void *data, DWORD size, DWORD type)
{
	part **link = find(self, name), *const made = make_room(sizeof *made);
	if (made) {
		made->name = copy_text(name);
		made->data = copy_bytes(data, size);
		made->size = size;
		made->type = type;
	}
	if (!made || !made->name || !made->data) {
		if (made) {
			give_back(made->name);
			give_back(made->data);
			give_back(made);
		}
		return DPNERR_OUTOFMEMORY;
	}
	if (*link)
		drop_part(link);
	else if (!lstrcmpiW(name, DPNA_KEY_PROVIDER))
		link = &self->parts;
	made->next = *link;
	*link = made;
	return DPN_OK;
}

static HRESULT give(const void *data, DWORD size, void *out, DWORD *room)
{
	const BOOL fits = out && *room >= size;
	*room = size;
	if (!fits)
		return DPNERR_BUFFERTOOSMALL;
	memcpy(out, data, size);
	return DPN_OK;
}

/* ---- the URL ---- */

static BOOL is_plain(WCHAR c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_'; }
