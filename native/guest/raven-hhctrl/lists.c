/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: the contents and the index, which books keep as pages of nested lists whose items are objects with values. */
#include "hhctrl.h"

typedef struct {
	const WCHAR *at;
	/* The tag read last, its name in small letters, and where its attributes are. */
	WCHAR tag[16];
	const WCHAR *attributes, *end;
	BOOL closing;
} reader;

static BOOL next_tag(reader *self)
{
	int length = 0;
	const WCHAR *at = self->at;
	while (*at) {
		if (*at != '<') {
			++at;
			continue;
		}
		if (!StrCmpNW(at, L"<!--", 4)) {
			const WCHAR *const over = StrStrW(at + 4, L"-->");
			at = over ? over + 3 : at + lstrlenW(at);
			continue;
		}
		++at;
		self->closing = *at == '/';
		at += self->closing;
		while (*at && *at != '>' && *at != ' ' && *at != '\t' && *at != '\r' && *at != '\n') {
			if (length < ARRAYSIZE(self->tag) - 1)
				self->tag[length++] = (WCHAR)(ULONG_PTR)CharLowerW((LPWSTR)(ULONG_PTR)*at);
			++at;
		}
		self->tag[length] = 0;
		self->attributes = at;
		/* A value in quotes may have the sign of the end. */
		while (*at && *at != '>') {
			if (*at == '"') {
				const WCHAR *const over = StrChrW(at + 1, '"');
				if (!over)
					break;
				at = over;
			}
			++at;
		}
		self->end = at;
		self->at = *at ? at + 1 : at;
		return TRUE;
	}
	self->at = at;
	return FALSE;
}

/* The signs an address or a name may be written with. */
static void unescape(WCHAR *text)
{
	static const struct {
		const WCHAR *name;
		WCHAR sign;
	} signs[] = {{L"amp;", '&'}, {L"lt;", '<'}, {L"gt;", '>'}, {L"quot;", '"'}, {L"nbsp;", 0xa0}, {L"apos;", '\''}};
	WCHAR *to = text;
	while (*text) {
		int index = 0, over;
		if (*text != '&') {
			*to++ = *text++;
			continue;
		}
		if (text[1] == '#') {
			int number = 0;
			const BOOL hexadecimal = text[2] == 'x' || text[2] == 'X';
			WCHAR *const end = StrChrW(text, ';');
			if (end && end - text < 10) {
				WCHAR digits[12] = L"0x";
				lstrcpynW(digits + (hexadecimal ? 2 : 0), text + (hexadecimal ? 3 : 2), end - text - (hexadecimal ? 2 : 1));
				if (StrToIntExW(digits, hexadecimal ? STIF_SUPPORT_HEX : STIF_DEFAULT, &number) && number > 0 && number < 0x10000) {
					*to++ = (WCHAR)number;
					text = end + 1;
					continue;
				}
			}
		}
		while (index < ARRAYSIZE(signs) && StrCmpNW(text + 1, signs[index].name, lstrlenW(signs[index].name)))
			++index;
		over = index < ARRAYSIZE(signs) ? lstrlenW(signs[index].name) + 1 : 1;
		*to++ = index < ARRAYSIZE(signs) ? signs[index].sign : '&';
		text += over;
	}
	*to = 0;
}

static WCHAR *attribute(const reader *self, const WCHAR *name)
{
	const WCHAR *at = self->attributes;
	const int own = lstrlenW(name);
	while (at < self->end) {
		const WCHAR *start, *value;
		int length;
		at += StrSpnW(at, L" \t\r\n/");
		start = at;
		at += StrCSpnW(at, L" \t\r\n=>");
		length = at - start;
		at += StrSpnW(at, L" \t\r\n");
		if (at >= self->end || (!length && *at != '='))
			break;
		if (*at != '=')
			continue;
		at += 1 + StrSpnW(at + 1, L" \t\r\n");
		value = at;
		if (*at == '"' || *at == '\'') {
			const WCHAR *const over = StrChrW(at + 1, *at);
			value = at + 1;
			at = over && over <= self->end ? over : self->end;
		} else {
			at += StrCSpnW(at, L" \t\r\n>");
		}
		if (length == own && !StrCmpNIW(start, name, own)) {
			WCHAR *const made = copy_part(value, at - value);
			if (made)
				unescape(made);
			return made;
		}
		at += *at == '"' || *at == '\'';
	}
	return NULL;
}

/* One more text at the end of a row of them. */
static WCHAR *append(WCHAR *row, const WCHAR *text)
{
	const WCHAR *end = row;
	SIZE_T used;
	WCHAR *grown;
	while (end && *end)
		end += lstrlenW(end) + 1;
	used = end - row;
	if (!(grown = resize(row, (used + lstrlenW(text) + 2) * sizeof *grown)))
		return row;
	lstrcpyW(grown + used, *text ? text : L" ");
	grown[used + lstrlenW(grown + used) + 1] = 0;
	return grown;
}

static BOOL add_entry(listing *out, const entry *one)
{
	entry *grown;
	if (!(out->count & 63)) {
		if (!(grown = resize(out->entries, (out->count + 64) * sizeof *grown)))
			return FALSE;
		out->entries = grown;
	}
	out->entries[out->count++] = *one;
	return TRUE;
}

static void drop_entry(entry *one)
{
	release_memory(one->name);
	release_memory(one->pages);
	release_memory(one->titles);
	ZeroMemory(one, sizeof *one);
}

/* An item is an object of the kind text/sitemap. Its first Name is its own; in an index each further Name is the title of the page after it. */
static void read_entry(reader *from, int depth, listing *out)
{
	entry made = {0};
	WCHAR *title = NULL;
	made.depth = max(depth, 0);
	while (next_tag(from) && !(from->closing && !lstrcmpW(from->tag, L"object"))) {
		WCHAR *name, *value;
		if (lstrcmpW(from->tag, L"param"))
			continue;
		name = attribute(from, L"name");
		value = attribute(from, L"value");
		if (name && value) {
			if (!lstrcmpiW(name, L"Name")) {
				if (!made.name) {
					made.name = value;
				} else {
					release_memory(title);
					title = value;
				}
				value = NULL;
			} else if (!lstrcmpiW(name, L"Local")) {
				made.pages = append(made.pages, value);
				made.titles = append(made.titles, title ? title : made.name ? made.name : value);
			}
		}
		release_memory(name);
		release_memory(value);
	}
	release_memory(title);
	if (!made.name || !add_entry(out, &made))
		drop_entry(&made);
}

BOOL read_list(const book *one, const WCHAR *file, listing *out)
{
	char *const bytes = file ? read_part(one, file, NULL) : NULL;
	WCHAR *const text = bytes ? widen(bytes, -1, one->code_page) : NULL;
	reader from = {text};
	int depth = -1;
	release_memory(bytes);
	if (!text)
		return FALSE;
	while (next_tag(&from)) {
		if (!lstrcmpW(from.tag, L"ul")) {
			depth += from.closing ? -1 : 1;
		} else if (!lstrcmpW(from.tag, L"object") && !from.closing) {
			WCHAR *const kind = attribute(&from, L"type");
			if (kind && !lstrcmpiW(kind, L"text/sitemap"))
				read_entry(&from, depth, out);
			release_memory(kind);
		}
	}
	release_memory(text);
	return out->count > 0;
}

void clear_list(listing *one)
{
	while (one->count)
		drop_entry(&one->entries[--one->count]);
	release_memory(one->entries);
	one->entries = NULL;
}
