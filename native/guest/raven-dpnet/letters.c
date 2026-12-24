/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: how the messages between the machines of a session are made and read. */
#include "session.h"

void *make_room(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }

void give_back(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

void put(letter *self, const void *bytes, DWORD size)
{
	if (self->failed || !size)
		return;
	if (self->size + size > self->room) {
		const DWORD room = (self->size + size) * 2 + 64;
		BYTE *const grown = make_room(room);
		if (!grown) {
			self->failed = TRUE;
			return;
		}
		memcpy(grown, self->bytes, self->size);
		give_back(self->bytes);
		self->bytes = grown;
		self->room = room;
	}
	memcpy(self->bytes + self->size, bytes, size);
	self->size += size;
}

void put_number(letter *self, DWORD number) { put(self, &number, sizeof number); }

void start_letter(letter *self, DWORD kind)
{
	*self = (letter){0};
	put_number(self, kind);
}

DWORD put_hole(letter *self)
{
	const DWORD at = self->size;
	put_number(self, 0);
	put_number(self, 0);
	return at;
}

void fill_hole(letter *self, DWORD hole, const void *bytes, DWORD size)
{
	const DWORD place[2] = {self->size - 4, size};
	if (!size || self->failed)
		return;
	memcpy(self->bytes + hole, place, sizeof place);
	put(self, bytes, size);
}

void drop_letter(letter *self)
{
	give_back(self->bytes);
	*self = (letter){0};
}

DWORD number_at(const view *self, DWORD at)
{
	DWORD number = 0;
	if (at <= self->size && self->size - at >= sizeof number)
		memcpy(&number, self->bytes + at, sizeof number);
	return number;
}

BOOL piece_at(const view *self, DWORD at, const BYTE **bytes, DWORD *size)
{
	const DWORD place = number_at(self, at);
	*size = place ? number_at(self, at + 4) : 0;
	*bytes = NULL;
	if (!*size)
		return TRUE;
	if (place > self->size - 4 || *size > self->size - 4 - place)
		return FALSE;
	*bytes = self->bytes + 4 + place;
	return TRUE;
}

DWORD text_size(const WCHAR *text) { return text ? (lstrlenW(text) + 1) * sizeof *text : 0; }

WCHAR *text_of(const BYTE *bytes, DWORD size)
{
	WCHAR *const made = bytes && size >= sizeof(WCHAR) ? make_room(size + sizeof(WCHAR)) : NULL;
	if (made)
		memcpy(made, bytes, size & ~1u);
	return made;
}

void *copy_bytes(const void *bytes, DWORD size)
{
	void *const made = bytes && size ? make_room(size) : NULL;
	if (made)
		memcpy(made, bytes, size);
	return made;
}

WCHAR *copy_text(const WCHAR *text) { return copy_bytes(text, text_size(text)); }
