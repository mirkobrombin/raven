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

typedef struct {
	WCHAR *text;
	DWORD size, room;
} url;

static void put_character(url *self, WCHAR c)
{
	if (self->size < self->room)
		self->text[self->size] = c;
	++self->size;
}

static void put_escaped(url *self, BYTE c)
{
	static const char digits[] = "0123456789ABCDEF";
	if (is_plain(c)) {
		put_character(self, c);
		return;
	}
	put_character(self, '%');
	put_character(self, digits[c >> 4]);
	put_character(self, digits[c & 15]);
}

static void put_text(url *self, const WCHAR *text)
{
	for (; *text; ++text)
		put_escaped(self, *text < 256 ? (BYTE)*text : '?');
}

static void put_part(url *self, const part *one)
{
	WCHAR text[40];
	DWORD index;
	for (index = 0; one->name[index]; ++index)
		put_character(self, one->name[index]);
	put_character(self, '=');
	switch (one->type) {
	case DPNA_DATATYPE_STRING: put_text(self, (const WCHAR *)one->data); break;
	case DPNA_DATATYPE_DWORD:
		wsprintfW(text, L"%lu", *(const DWORD *)one->data);
		put_text(self, text);
		break;
	case DPNA_DATATYPE_GUID:
		StringFromGUID2((const GUID *)one->data, text, 40);
		put_text(self, text);
		break;
	default:
		for (index = 0; index < one->size; ++index)
			put_escaped(self, one->data[index]);
		break;
	}
}

/* The length counts the end of the text; `text` may be NULL. */
static DWORD write_url(const address *self, WCHAR *text, DWORD room)
{
	url made = {text, 0, text ? room : 0};
	const WCHAR *head = DPNA_HEADER;
	const part *one;
	DWORD index;
	while (*head)
		put_character(&made, *head++);
	for (one = self->parts; one; one = one->next) {
		if (one != self->parts)
			put_character(&made, ';');
		put_part(&made, one);
	}
	if (self->user_size)
		put_character(&made, '#');
	for (index = 0; index < self->user_size; ++index)
		put_escaped(&made, self->user[index]);
	put_character(&made, 0);
	return made.size;
}

static int digit_of(WCHAR c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* Undoes the escapes of a piece in place, and gives its length. */
static DWORD unescape(WCHAR *text)
{
	WCHAR *out = text;
	const WCHAR *in = text;
	while (*in) {
		if (*in == '%' && digit_of(in[1]) >= 0 && digit_of(in[2]) >= 0) {
			*out++ = (WCHAR)(digit_of(in[1]) << 4 | digit_of(in[2]));
			in += 3;
		} else
			*out++ = *in++;
	}
	*out = 0;
	return (DWORD)(out - text);
}
