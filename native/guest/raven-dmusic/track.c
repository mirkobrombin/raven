/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the object of a track, and what is the same for all kinds of them. */
#include "track.h"

/* An item of any kind, for a moment. */
typedef union {
	MUSIC_TIME time;
	double number;
	void *pointer;
	BYTE bytes[256];
} any_item;

/* ---- items ---- */

void *item_of(const track *self, DWORD index) { return self->items + index * self->type->size; }

static MUSIC_TIME time_of(const track *self, DWORD index) { return *(const MUSIC_TIME *)item_of(self, index); }

void *item_at(const track *self, MUSIC_TIME time, MUSIC_TIME *next)
{
	DWORD index = 0;
	while (index < self->count && time_of(self, index) <= time)
		++index;
	if (next)
		*next = index < self->count ? time_of(self, index) - time : 0;
	return index ? item_of(self, index - 1) : NULL;
}

HRESULT put_item(track *self, const void *item)
{
	const DWORD size = self->type->size;
	DWORD at = self->count;
	/* The room doubles, so that a long file is read in time. */
	if (!(self->count & (self->count - 1)) || !self->items) {
		const DWORD room = max(self->count * 2, 1);
		BYTE *const grown = self->items ? LocalReAlloc(self->items, (SIZE_T)room * size, LMEM_MOVEABLE) : LocalAlloc(LMEM_FIXED, (SIZE_T)room * size);
		if (!grown)
			return E_OUTOFMEMORY;
		self->items = grown;
	}
	while (at && time_of(self, at - 1) > *(const MUSIC_TIME *)item)
		--at;
	memmove(self->items + (at + 1) * size, self->items + at * size, (self->count - at) * size);
	memcpy(self->items + at * size, item, size);
	++self->count;
	return S_OK;
}

void clear_items(track *self)
{
	while (self->count) {
		--self->count;
		if (self->type->drop)
			self->type->drop(item_of(self, self->count));
	}
	LocalFree(self->items);
	self->items = NULL;
}

HRESULT load_items(track *self, const chunk *from)
{
	any_item item;
	const BYTE *items;
	DWORD step, count = items_of(from, &step, &items), index;
	HRESULT status = S_OK;
	for (index = 0; index < count && SUCCEEDED(status); ++index) {
		memset(&item, 0, sizeof item);
		memcpy(&item, items + index * step, min(step, self->type->size));
		status = put_item(self, &item);
	}
	return status;
}

/* ---- IDirectMusicTrack8 ---- */

static track *of_track(IDirectMusicTrack8 *self) { return (track *)self; }

static HRESULT WINAPI track_init(IDirectMusicTrack8 *self, IDirectMusicSegment *segment)
{
	(void)self;
	return segment ? S_OK : E_POINTER;
}

static HRESULT WINAPI track_begin(IDirectMusicTrack8 *self, IDirectMusicSegmentState *state, IDirectMusicPerformance *performance, void **data, DWORD id,
	DWORD flags)
{
	const SIZE_T memory = of_track(self)->type->memory;
	(void)state, (void)performance, (void)id, (void)flags;
	if (!data)
		return E_POINTER;
	*data = memory ? LocalAlloc(LPTR, memory) : NULL;
	return memory && !*data ? E_OUTOFMEMORY : S_OK;
}
