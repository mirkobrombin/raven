/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The settings of a XACT project (an .xgs file): its categories, its variables, the curves by which they move sounds, and its reverb. */
#include "xact_private.h"
#include <math.h>

#define SETTINGS_MAGIC 0x46534758
#define SETTINGS_TOOL 42
/* Where the sum of all that follows it stands. */
#define SUM_AT 8
#define SUMMED_FROM 18
#define SIX_DECIBELS 1.9952623149688795

void *arena_take(arena **from, SIZE_T size)
{
	arena *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made + size + 8);
	if (!made)
		return NULL;
	made->next = *from;
	*from = made;
	return (void *)(((UINT_PTR)(made + 1) + 7) & ~(UINT_PTR)7);
}

void arena_free(arena **all)
{
	while (*all) {
		arena *const gone = *all;
		*all = gone->next;
		HeapFree(GetProcessHeap(), 0, gone);
	}
}

float volume_of(UINT32 byte)
{
	const double part = byte / 255.0;
	return (float)(part * part * SIX_DECIBELS);
}

float curve_at(const curve *self, float x)
{
	const curve_point *const points = self->points;
	if (!self->count)
		return 0;
	if (x <= points[0].x)
		return points[0].y;
	for (UINT32 at = 0; at + 1 < self->count; ++at) {
		const curve_point *const from = points + at, *const to = from + 1;
		if (x > to->x || to->x <= from->x)
			continue;
		const float part = (x - from->x) / (to->x - from->x), rise = to->y - from->y;
		switch (from->shape) {
		case 1:
			return from->y + rise * (1 - powf(1 - powf(part, 1 / 1.5f), 1.5f));
		case 2:
			return from->y + rise * (1 - powf(1 - powf(part, 1.5f), 1 / 1.5f));
		case 3:
			return from->y + rise * (rise > 0 ? 1 - (1 - (float)sqrt(part)) * (1 - (float)sqrt(part)) : 1 - (float)sqrt(1 - part * part));
		default:
			return from->y + rise * part;
		}
	}
	return points[self->count - 1].y;
}

/* The names lie one after the other, each found by its place in a table of six bytes a name. */
static const char *name_at(reader from, UINT32 table, UINT32 index)
{
	go_to(&from, table + index * 6);
	go_to(&from, take(&from, 4));
	return !from.bad && memchr(from.at, 0, from.end - from.at) ? (const char *)from.at : NULL;
}

static HRESULT read_categories(settings *out, reader from, UINT32 offset, UINT32 names)
{
	go_to(&from, offset);
	if (!(out->categories = arena_take(&out->memory, out->category_count * sizeof *out->categories)))
		return E_OUTOFMEMORY;
	for (UINT32 at = 0; at < out->category_count; ++at) {
		category *const made = out->categories + at;
		made->limit = (BYTE)take(&from, 1);
		made->fade_in = (WORD)take(&from, 2);
		made->fade_out = (WORD)take(&from, 2);
		made->behaviour = (BYTE)(take(&from, 1) >> 3);
		made->parent = (WORD)take(&from, 2);
		made->volume = volume_of(take(&from, 1));
		skip(&from, 1);
		made->wanted = 1;
		made->name = name_at(from, names, at);
		if (from.bad || !made->name || (made->parent != XACT_NONE && made->parent >= out->category_count))
			return XACT_INVALID_DATA;
	}
	return S_OK;
}
