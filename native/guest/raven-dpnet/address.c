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

static HRESULT read_part(address *self, const WCHAR *name, WCHAR *value)
{
	static const WCHAR *const identities[] = {DPNA_KEY_PROVIDER, DPNA_KEY_DEVICE, DPNA_KEY_PROGRAM, DPNA_KEY_APPLICATION_INSTANCE},
		*const numbers[] = {DPNA_KEY_PORT, DPNA_KEY_BAUD, DPNA_KEY_TRAVERSALMODE, DPNA_KEY_PROCESSOR};
	DWORD number = 0, index;
	GUID identity;
	unescape(value);
	for (index = 0; index < 4; ++index)
		if (!lstrcmpiW(name, identities[index])) {
			if (!index && !lstrcmpiW(value, DPNA_VALUE_TCPIPPROVIDER))
				identity = CLSID_DP8SP_TCPIP;
			else if (FAILED(CLSIDFromString(value, &identity)))
				return DPNERR_INVALIDURL;
			return add(self, name, &identity, sizeof identity, DPNA_DATATYPE_GUID);
		}
	for (index = 0; index < 4; ++index)
		if (!lstrcmpiW(name, numbers[index])) {
			for (; *value; ++value) {
				if (*value < '0' || *value > '9')
					return DPNERR_INVALIDURL;
				number = number * 10 + *value - '0';
			}
			return add(self, name, &number, sizeof number, DPNA_DATATYPE_DWORD);
		}
	return add(self, name, value, text_size(value), DPNA_DATATYPE_STRING);
}

static HRESULT parse(address *self, const WCHAR *text)
{
	const DWORD head = sizeof DPNA_HEADER / sizeof(WCHAR) - 1;
	HRESULT status = DPN_OK;
	WCHAR *copy, *at, *end;
	DWORD index;
	for (index = 0; index < head; ++index)
		if ((text[index] | (text[index] >= 'A' && text[index] <= 'Z' ? 0x20 : 0)) != DPNA_HEADER[index])
			return DPNERR_INVALIDURL;
	if (text[head] == '/')
		return DPNERR_INVALIDURL;
	if (!(copy = copy_text(text + head)))
		return DPNERR_OUTOFMEMORY;
	clear(self);
	for (at = copy; *at && *at != '#'; at = end) {
		WCHAR *value = at, mark;
		for (end = at; *end && *end != ';' && *end != '#'; ++end)
			;
		mark = *end;
		*end = 0;
		while (*value && *value != '=')
			++value;
		if (value == at || !*value || !value[1])
			status = DPNERR_INVALIDURL;
		else {
			*value = 0;
			status = read_part(self, at, value + 1);
		}
		if (FAILED(status))
			break;
		*end = mark;
		if (mark == ';')
			++end;
	}
	if (SUCCEEDED(status) && *at == '#' && at[1]) {
		const DWORD size = unescape(at + 1);
		if (!(self->user = make_room(size)))
			status = DPNERR_OUTOFMEMORY;
		else
			for (self->user_size = size, index = 0; index < size; ++index)
				self->user[index] = (BYTE)at[1 + index];
	}
	give_back(copy);
	if (FAILED(status))
		clear(self);
	return status;
}

/* ---- IDirectPlay8Address ---- */

static HRESULT query(address *self, REFIID iid, void **out)
{
	if (!out)
		return DPNERR_INVALIDPOINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IDirectPlay8Address))
		*out = &self->face;
	else if (same(iid, &IID_IDirectPlay8AddressIP))
		*out = &self->ip;
	else {
		*out = NULL;
		return DPNERR_NOINTERFACE;
	}
	InterlockedIncrement(&self->references);
	return DPN_OK;
}

static ULONG release(address *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		clear(self);
		DeleteCriticalSection(&self->lock);
		give_back(self);
	}
	return left;
}

static HRESULT leave(address *self, HRESULT status)
{
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI address_query(IDirectPlay8Address *face, REFIID iid, void **out) { return query(of(face), iid, out); }
static ULONG WINAPI address_reference(IDirectPlay8Address *face) { return InterlockedIncrement(&of(face)->references); }
static ULONG WINAPI address_release(IDirectPlay8Address *face) { return release(of(face)); }

static HRESULT WINAPI address_from_url(IDirectPlay8Address *face, WCHAR *text)
{
	if (!text)
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&of(face)->lock);
	return leave(of(face), parse(of(face), text));
}

static HRESULT WINAPI address_from_url_a(IDirectPlay8Address *face, CHAR *text)
{
	const DWORD size = text ? lstrlenA(text) + 1 : 0;
	WCHAR *const wide = size ? make_room(size * sizeof *wide) : NULL;
	HRESULT status;
	if (!text)
		return DPNERR_INVALIDPOINTER;
	if (!wide)
		return DPNERR_OUTOFMEMORY;
	MultiByteToWideChar(CP_ACP, 0, text, size, wide, size);
	status = address_from_url(face, wide);
	give_back(wide);
	return status;
}

static HRESULT copy_parts(address *to, address *from)
{
	HRESULT status = DPN_OK;
	const part *one;
	EnterCriticalSection(&from->lock);
	for (one = from->parts; one && SUCCEEDED(status); one = one->next)
		status = add(to, one->name, one->data, one->size, one->type);
	if (from->user_size && SUCCEEDED(status)) {
		if ((to->user = copy_bytes(from->user, from->user_size)))
			to->user_size = from->user_size;
		else
			status = DPNERR_OUTOFMEMORY;
	}
	return leave(from, status);
}

static HRESULT WINAPI address_duplicate(IDirectPlay8Address *face, IDirectPlay8Address **out)
{
	HRESULT status;
	if (!out)
		return DPNERR_INVALIDPOINTER;
	if (FAILED(status = make_address(&IID_IDirectPlay8Address, (void **)out)))
		return status;
	if (FAILED(status = copy_parts(of(*out), of(face)))) {
		IDirectPlay8Address_Release(*out);
		*out = NULL;
	}
	return status;
}

static HRESULT WINAPI address_set_equal(IDirectPlay8Address *face, IDirectPlay8Address *other)
{
	if (!other || other->lpVtbl != &address_table)
		return DPNERR_INVALIDPOINTER;
	if (other == face)
		return DPN_OK;
	EnterCriticalSection(&of(face)->lock);
	clear(of(face));
	return leave(of(face), copy_parts(of(face), of(other)));
}

static HRESULT WINAPI address_is_equal(IDirectPlay8Address *face, IDirectPlay8Address *other)
{
	address *const self = of(face), *const with = other ? of(other) : NULL;
	HRESULT status = DPNSUCCESS_EQUAL;
	DWORD count = 0;
	const part *one;
	if (!other || other->lpVtbl != &address_table)
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	for (one = self->parts; one; one = one->next, ++count) {
		const part *const like = *find(with, one->name);
		if (!like || like->type != one->type || like->size != one->size || memcmp(like->data, one->data, one->size))
			status = DPNSUCCESS_NOTEQUAL;
	}
	for (one = with->parts; one; one = one->next)
		--count;
	if (count || self->user_size != with->user_size || (self->user_size && memcmp(self->user, with->user, self->user_size)))
		status = DPNSUCCESS_NOTEQUAL;
	return leave(self, status);
}

static HRESULT WINAPI address_clear(IDirectPlay8Address *face)
{
	EnterCriticalSection(&of(face)->lock);
	clear(of(face));
	return leave(of(face), DPN_OK);
}

static HRESULT WINAPI address_url(IDirectPlay8Address *face, WCHAR *out, DWORD *length)
{
	address *const self = of(face);
	DWORD needed;
	BOOL fits;
	if (!length || (*length && !out))
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	needed = write_url(self, NULL, 0);
	fits = *length >= needed;
	if (fits)
		write_url(self, out, needed);
	*length = needed;
	return leave(self, fits ? DPN_OK : DPNERR_BUFFERTOOSMALL);
}

static HRESULT WINAPI address_url_a(IDirectPlay8Address *face, CHAR *out, DWORD *length)
{
	DWORD needed = 0, index;
	WCHAR *wide;
	HRESULT status;
	if (!length || (*length && !out))
		return DPNERR_INVALIDPOINTER;
	address_url(face, NULL, &needed);
	if (*length < needed) {
		*length = needed;
		return DPNERR_BUFFERTOOSMALL;
	}
	if (!(wide = make_room(needed * sizeof *wide)))
		return DPNERR_OUTOFMEMORY;
	/* Everything that is no plain letter is escaped. */
	if (SUCCEEDED(status = address_url(face, wide, &needed)))
		for (index = 0; index < needed; ++index)
			out[index] = (char)wide[index];
	*length = needed;
	give_back(wide);
	return status;
}

static HRESULT WINAPI address_part(IDirectPlay8Address *face, const WCHAR *name, void *out, DWORD *size, DWORD *type)
{
	address *const self = of(face);
	const part *one;
	if (!name || !size || !type || (*size && !out))
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	if (!(one = *find(self, name)))
		return leave(self, DPNERR_DOESNOTEXIST);
	*type = one->type;
	return leave(self, give(one->data, one->size, out, size));
}

static HRESULT get_identity(address *self, const WCHAR *name, GUID *out)
{
	DWORD size = sizeof *out, type;
	return out ? address_part(&self->face, name, out, &size, &type) : DPNERR_INVALIDPOINTER;
}

static HRESULT WINAPI address_part_at(IDirectPlay8Address *face, DWORD index, WCHAR *name, DWORD *length, void *out, DWORD *size, DWORD *type)
{
	address *const self = of(face);
	const part *one;
	DWORD needed;
	HRESULT status;
	if (!length || !size || !type || (*size && !out) || (*length && !name))
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	for (one = self->parts; one && index; one = one->next)
		--index;
	if (!one)
		return leave(self, DPNERR_DOESNOTEXIST);
	needed = lstrlenW(one->name) + 1;
	*type = one->type;
	if (*length < needed || *size < one->size) {
		*size = one->size;
		status = DPNERR_BUFFERTOOSMALL;
	} else {
		memcpy(name, one->name, needed * sizeof *name);
		status = give(one->data, one->size, out, size);
	}
	*length = needed;
	return leave(self, status);
}

static HRESULT WINAPI address_add(IDirectPlay8Address *face, const WCHAR *name, const void *data, DWORD size, DWORD type)
{
	address *const self = of(face);
	HRESULT status;
	if (!name || !data)
		return DPNERR_INVALIDPOINTER;
	if ((type == DPNA_DATATYPE_DWORD && size != sizeof(DWORD)) || (type == DPNA_DATATYPE_GUID && size != sizeof(GUID)) || !size)
		return DPNERR_INVALIDPARAM;
	EnterCriticalSection(&self->lock);
	if (type == DPNA_DATATYPE_STRING_ANSI) {
		const int length = lstrlenA(data) + 1;
		WCHAR *const wide = make_room(length * sizeof *wide);
		if (!wide)
			return leave(self, DPNERR_OUTOFMEMORY);
		MultiByteToWideChar(CP_ACP, 0, data, length, wide, length);
		status = add(self, name, wide, length * sizeof *wide, DPNA_DATATYPE_STRING);
		give_back(wide);
	} else if (type == DPNA_DATATYPE_STRING)
		status = add(self, name, data, text_size(data), type);
	else
		status = type == DPNA_DATATYPE_DWORD || type == DPNA_DATATYPE_GUID || type == DPNA_DATATYPE_BINARY ? add(self, name, data, size, type) :
			DPNERR_INVALIDPARAM;
	return leave(self, status);
}

static HRESULT WINAPI address_provider(IDirectPlay8Address *face, GUID *out) { return get_identity(of(face), DPNA_KEY_PROVIDER, out); }
static HRESULT WINAPI address_device(IDirectPlay8Address *face, GUID *out) { return get_identity(of(face), DPNA_KEY_DEVICE, out); }

static HRESULT WINAPI address_set_provider(IDirectPlay8Address *face, const GUID *in)
{
	return address_add(face, DPNA_KEY_PROVIDER, in, sizeof *in, DPNA_DATATYPE_GUID);
}

static HRESULT WINAPI address_set_device(IDirectPlay8Address *face, const GUID *in)
{
	return address_add(face, DPNA_KEY_DEVICE, in, sizeof *in, DPNA_DATATYPE_GUID);
}

static HRESULT WINAPI address_user(IDirectPlay8Address *face, void *out, DWORD *size)
{
	address *const self = of(face);
	if (!size || (*size && !out))
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&self->lock);
	if (!self->user_size)
		return leave(self, DPNERR_DOESNOTEXIST);
	return leave(self, give(self->user, self->user_size, out, size));
}

static HRESULT WINAPI address_set_user(IDirectPlay8Address *face, const void *data, DWORD size)
{
	address *const self = of(face);
	BYTE *const made = copy_bytes(data, size);
	if (size && !data)
		return DPNERR_INVALIDPOINTER;
	if (size && !made)
		return DPNERR_OUTOFMEMORY;
	EnterCriticalSection(&self->lock);
	give_back(self->user);
	self->user = made;
	self->user_size = size;
	return leave(self, DPN_OK);
}

static HRESULT WINAPI address_count(IDirectPlay8Address *face, DWORD *out)
{
	const part *one;
	if (!out)
		return DPNERR_INVALIDPOINTER;
	EnterCriticalSection(&of(face)->lock);
	for (*out = 0, one = of(face)->parts; one; one = one->next)
		++*out;
	return leave(of(face), DPN_OK);
}

/* An address of DirectPlay 4: pieces with a GUID and a size each. */
static HRESULT WINAPI address_from_old(IDirectPlay8Address *face, void *data, DWORD size)
{
	static const GUID provider = {0x07d916c0, 0xe0af, 0x11cf, {0x9c, 0x4e, 0x00, 0xa0, 0xc9, 0x05, 0x42, 0x5e}},
		tcp = {0x36e95ee0, 0x8577, 0x11cf, {0x96, 0x0c, 0x00, 0x80, 0xc7, 0x53, 0x4e, 0x82}},
		host_a = {0xc4a54da0, 0xe0af, 0x11cf, {0x9c, 0x4e, 0x00, 0xa0, 0xc9, 0x05, 0x42, 0x5e}},
		host = {0xe63232a0, 0x9dbf, 0x11d0, {0x9c, 0xc1, 0x00, 0xa0, 0xc9, 0x05, 0x42, 0x5e}},
		port = {0xe4524541, 0x8ea5, 0x11d1, {0x8a, 0x96, 0x00, 0x60, 0x97, 0xb0, 0x14, 0x11}};
	const BYTE *at = data;
	HRESULT status = DPN_OK;
	if (!data)
		return DPNERR_INVALIDPOINTER;
	address_clear(face);
	while (size && SUCCEEDED(status)) {
		struct {
			GUID kind;
			DWORD size;
		} head;
		if (size < sizeof head)
			return DPNERR_INVALIDADDRESSFORMAT;
		memcpy(&head, at, sizeof head);
		at += sizeof head;
		size -= sizeof head;
		if (head.size > size)
			return DPNERR_INVALIDADDRESSFORMAT;
		if (same(&head.kind, &provider) && head.size == sizeof(GUID))
			status = same((const GUID *)at, &tcp) ? address_set_provider(face, &CLSID_DP8SP_TCPIP) : DPNERR_INVALIDADDRESSFORMAT;
		else if (same(&head.kind, &host_a) && head.size > 1 && !at[head.size - 1])
			status = address_add(face, DPNA_KEY_HOSTNAME, at, head.size, DPNA_DATATYPE_STRING_ANSI);
		else if (same(&head.kind, &host) && head.size > sizeof(WCHAR) && !at[head.size - 1] && !at[head.size - 2])
			status = address_add(face, DPNA_KEY_HOSTNAME, at, head.size, DPNA_DATATYPE_STRING);
		else if (same(&head.kind, &port) && head.size >= sizeof(WORD)) {
			const DWORD number = *(const WORD *)at;
			status = address_add(face, DPNA_KEY_PORT, &number, sizeof number, DPNA_DATATYPE_DWORD);
		}
		at += head.size;
		size -= head.size;
	}
	return status;
}

static IDirectPlay8AddressVtbl address_table = {address_query, address_reference, address_release, address_from_url, address_from_url_a, address_duplicate,
	address_set_equal, address_is_equal, address_clear, address_url, address_url_a, address_provider, address_user, address_set_provider, address_set_user,
	address_count, address_part, address_part_at, address_add, address_device, address_set_device, address_from_old};

/* ---- IDirectPlay8AddressIP ---- */

static HRESULT WINAPI ip_query(IDirectPlay8AddressIP *face, REFIID iid, void **out) { return query(of_ip(face), iid, out); }
static ULONG WINAPI ip_reference(IDirectPlay8AddressIP *face) { return InterlockedIncrement(&of_ip(face)->references); }
static ULONG WINAPI ip_release(IDirectPlay8AddressIP *face) { return release(of_ip(face)); }

static HRESULT WINAPI ip_build(IDirectPlay8AddressIP *face, const WCHAR *host, USHORT port)
{
	IDirectPlay8Address *const self = &of_ip(face)->face;
	const DWORD number = port;
	HRESULT status;
	if (!host)
		return DPNERR_INVALIDPOINTER;
	address_clear(self);
	if (SUCCEEDED(status = address_set_provider(self, &CLSID_DP8SP_TCPIP)) &&
		SUCCEEDED(status = address_add(self, DPNA_KEY_HOSTNAME, host, text_size(host), DPNA_DATATYPE_STRING)) && port)
		status = address_add(self, DPNA_KEY_PORT, &number, sizeof number, DPNA_DATATYPE_DWORD);
	return status;
}

static HRESULT WINAPI ip_from_socket(IDirectPlay8AddressIP *face, const SOCKADDR *from)
{
	const SOCKADDR_IN *const there = (const SOCKADDR_IN *)from;
	const BYTE *const parts = (const BYTE *)&there->sin_addr;
	WCHAR text[20];
	if (!from)
		return DPNERR_INVALIDPOINTER;
	if (from->sa_family != AF_INET)
		return DPNERR_INVALIDPARAM;
	wsprintfW(text, L"%u.%u.%u.%u", parts[0], parts[1], parts[2], parts[3]);
	return ip_build(face, text, ntohs(there->sin_port));
}

static HRESULT WINAPI ip_build_local(IDirectPlay8AddressIP *face, const GUID *adapter, USHORT port)
{
	IDirectPlay8Address *const self = &of_ip(face)->face;
	const DWORD number = port;
	HRESULT status;
	if (!adapter)
		return DPNERR_INVALIDPOINTER;
	address_clear(self);
	if (SUCCEEDED(status = address_set_provider(self, &CLSID_DP8SP_TCPIP)) && SUCCEEDED(status = address_set_device(self, adapter)) && port)
		status = address_add(self, DPNA_KEY_PORT, &number, sizeof number, DPNA_DATATYPE_DWORD);
	return status;
}

static HRESULT WINAPI ip_socket(IDirectPlay8AddressIP *face, SOCKADDR *out, DWORD *size)
{
	SOCKADDR_IN found;
	BOOL host, port;
	HRESULT status;
	if (!size)
		return DPNERR_INVALIDPOINTER;
	if (FAILED(status = read_address(&of_ip(face)->face, &found, &host, &port)))
		return status;
	return host ? give(&found, sizeof found, out, size) : DPNERR_INCOMPLETEADDRESS;
}

static HRESULT get_port(address *self, USHORT *out)
{
	DWORD number = 0, size = sizeof number, type;
	const HRESULT status = address_part(&self->face, DPNA_KEY_PORT, &number, &size, &type);
	*out = SUCCEEDED(status) ? (USHORT)number : 0;
	return status == DPNERR_DOESNOTEXIST ? DPN_OK : status;
}

static HRESULT WINAPI ip_local(IDirectPlay8AddressIP *face, GUID *adapter, USHORT *port)
{
	HRESULT status;
	if (!adapter || !port)
		return DPNERR_INVALIDPOINTER;
	if (FAILED(status = get_identity(of_ip(face), DPNA_KEY_DEVICE, adapter)))
		return status;
	return get_port(of_ip(face), port);
}

static HRESULT WINAPI ip_address(IDirectPlay8AddressIP *face, WCHAR *out, DWORD *length, USHORT *port)
{
	DWORD size, type;
	HRESULT status;
	if (!length || !port || (*length && !out))
		return DPNERR_INVALIDPOINTER;
	size = *length * sizeof *out;
	status = address_part(&of_ip(face)->face, DPNA_KEY_HOSTNAME, out, &size, &type);
	if (status != DPNERR_DOESNOTEXIST)
		*length = size / sizeof *out;
	return FAILED(status) ? status : get_port(of_ip(face), port);
}

static IDirectPlay8AddressIPVtbl ip_table = {ip_query, ip_reference, ip_release, ip_from_socket, ip_build, ip_build_local, ip_socket, ip_local, ip_address};

/* ---- for the rest of the component ---- */

HRESULT make_address(REFIID iid, void **out)
{
	address *const made = make_room(sizeof *made);
	HRESULT status;
	if (!made)
		return DPNERR_OUTOFMEMORY;
	made->face.lpVtbl = &address_table;
	made->ip.lpVtbl = &ip_table;
	made->references = 1;
	InitializeCriticalSection(&made->lock);
	status = query(made, iid, out);
	release(made);
	return status;
}

IDirectPlay8Address *address_of(const SOCKADDR_IN *from)
{
	IDirectPlay8Address *made;
	if (FAILED(make_address(&IID_IDirectPlay8Address, (void **)&made)))
		return NULL;
	ip_from_socket(&of(made)->ip, (const SOCKADDR *)from);
	return made;
}

static BOOL find_host(const WCHAR *name, IN_ADDR *out)
{
	char text[256];
	const HOSTENT *found;
	if (!WideCharToMultiByte(CP_ACP, 0, name, -1, text, sizeof text, NULL, NULL))
		return FALSE;
	out->s_addr = inet_addr(text);
	if (out->s_addr != INADDR_NONE || !lstrcmpA(text, "255.255.255.255"))
		return TRUE;
	if (!(found = gethostbyname(text)) || found->h_addrtype != AF_INET || !found->h_addr_list[0])
		return FALSE;
	memcpy(out, found->h_addr_list[0], sizeof *out);
	return TRUE;
}

HRESULT read_address(IDirectPlay8Address *from, SOCKADDR_IN *out, BOOL *has_host, BOOL *has_port)
{
	WCHAR name[256];
	DWORD size = sizeof name, type, number = 0;
	GUID provider;
	*out = (SOCKADDR_IN){.sin_family = AF_INET};
	*has_host = *has_port = FALSE;
	if (!from)
		return DPN_OK;
	if (SUCCEEDED(IDirectPlay8Address_GetSP(from, &provider)) && !same(&provider, &CLSID_DP8SP_TCPIP))
		return DPNERR_ADDRESSING;
	if (SUCCEEDED(IDirectPlay8Address_GetComponentByName(from, DPNA_KEY_HOSTNAME, name, &size, &type)) && type == DPNA_DATATYPE_STRING) {
		if (!find_host(name, &out->sin_addr))
			return DPNERR_INVALIDHOSTADDRESS;
		*has_host = TRUE;
	}
	size = sizeof number;
	if (SUCCEEDED(IDirectPlay8Address_GetComponentByName(from, DPNA_KEY_PORT, &number, &size, &type)) && type == DPNA_DATATYPE_DWORD && number) {
		if (number > 0xffff)
			return DPNERR_INVALIDENDPOINT;
		out->sin_port = htons((WORD)number);
		*has_port = TRUE;
	}
	return DPN_OK;
}

char *url_of(const SOCKADDR_IN *there)
{
	IDirectPlay8Address *const made = address_of(there);
	DWORD size = 0;
	char *text = NULL;
	if (!made)
		return NULL;
	IDirectPlay8Address_GetURLA(made, NULL, &size);
	if ((text = make_room(size)))
		IDirectPlay8Address_GetURLA(made, text, &size);
	IDirectPlay8Address_Release(made);
	return text;
}

BOOL read_url(const BYTE *text, DWORD size, SOCKADDR_IN *out)
{
	char *const copy = size ? make_room(size + 1) : NULL;
	IDirectPlay8Address *made = NULL;
	BOOL host = FALSE, port = FALSE;
	if (!copy)
		return FALSE;
	memcpy(copy, text, size);
	if (SUCCEEDED(make_address(&IID_IDirectPlay8Address, (void **)&made))) {
		if (FAILED(IDirectPlay8Address_BuildFromURLA(made, copy)) || FAILED(read_address(made, out, &host, &port)))
			host = FALSE;
		IDirectPlay8Address_Release(made);
	}
	give_back(copy);
	return host && port;
}
