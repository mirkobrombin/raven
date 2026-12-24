/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: memory, texts and the buffers of programs. */
#include "dplay_session.h"

void *make_room(SIZE_T size) { return LocalAlloc(LPTR, size); }
void give_back(void *memory) { LocalFree(memory); }

void *copy_bytes(const void *bytes, DWORD size)
{
	void *const made = bytes && size ? make_room(size) : NULL;
	return made ? memcpy(made, bytes, size) : NULL;
}

WCHAR *copy_text(const WCHAR *text) { return text ? copy_bytes(text, (lstrlenW(text) + 1) * sizeof *text) : NULL; }

WCHAR *widen(const void *text, BOOL narrow)
{
	WCHAR *made;
	int size;
	if (!text || !narrow)
		return copy_text(text);
	size = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
	if ((made = make_room(size * sizeof *made)))
		MultiByteToWideChar(CP_ACP, 0, text, -1, made, size);
	return made;
}

void *lay(sheet *self, const void *bytes, DWORD size)
{
	/* Structures may follow, which have pointers in them. */
	const DWORD at = (self->size + sizeof(void *) - 1) & ~(DWORD)(sizeof(void *) - 1);
	if (!size)
		return NULL;
	self->size = at + size;
	if (!self->bytes || self->size > self->room)
		return NULL;
	return bytes ? memcpy(self->bytes + at, bytes, size) : memset(self->bytes + at, 0, size);
}

void *lay_text(sheet *self, const WCHAR *text, BOOL narrow)
{
	void *place;
	int size;
	if (!text)
		return NULL;
	if (!narrow)
		return lay(self, text, (lstrlenW(text) + 1) * sizeof *text);
	size = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
	if ((place = lay(self, NULL, size)))
		WideCharToMultiByte(CP_ACP, 0, text, -1, place, size, NULL, NULL);
	return place;
}

HRESULT finish_sheet(const sheet *self, DWORD *size)
{
	const BOOL fits = self->bytes && self->size <= self->room;
	*size = self->size;
	return fits ? DP_OK : DPERR_BUFFERTOOSMALL;
}

/* ---- lists of IDs ---- */

BOOL has_id(const id_list *list, DWORD id)
{
	DWORD index;
	for (index = 0; index < list->count; ++index)
		if (list->ids[index] == id)
			return TRUE;
	return FALSE;
}

BOOL add_id(id_list *list, DWORD id)
{
	if (has_id(list, id))
		return FALSE;
	if (list->count == list->room) {
		const DWORD room = list->room ? 2 * list->room : 8;
		DWORD *const more = make_room(room * sizeof *more);
		if (!more)
			return FALSE;
		if (list->count)
			memcpy(more, list->ids, list->count * sizeof *more);
		give_back(list->ids);
		list->ids = more;
		list->room = room;
	}
	list->ids[list->count++] = id;
	return TRUE;
}
