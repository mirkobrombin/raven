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

static HRESULT read_variables(settings *out, reader from, UINT32 offset, UINT32 names)
{
	go_to(&from, offset);
	if (!(out->variables = arena_take(&out->memory, out->variable_count * sizeof *out->variables)))
		return E_OUTOFMEMORY;
	for (UINT32 at = 0; at < out->variable_count; ++at) {
		variable *const made = out->variables + at;
		made->flags = (BYTE)take(&from, 1);
		made->initial = made->value = take_float(&from);
		made->low = take_float(&from);
		made->high = take_float(&from);
		made->name = name_at(from, names, at);
		if (from.bad || !made->name)
			return XACT_INVALID_DATA;
	}
	return S_OK;
}

static HRESULT read_curves(settings *out, reader from, UINT32 offset)
{
	if (!out->curve_count)
		return S_OK;
	go_to(&from, offset);
	if (!(out->curves = arena_take(&out->memory, out->curve_count * sizeof *out->curves)))
		return E_OUTOFMEMORY;
	for (UINT32 at = 0; at < out->curve_count; ++at) {
		curve *const made = out->curves + at;
		made->code = (UINT32)(from.at - from.start);
		made->variable = (WORD)take(&from, 2);
		made->count = (BYTE)take(&from, 1);
		made->parameter = (WORD)take(&from, 2);
		if (from.bad || made->variable >= out->variable_count)
			return XACT_INVALID_DATA;
		if (!(made->points = arena_take(&out->memory, made->count * sizeof *made->points)))
			return E_OUTOFMEMORY;
		for (UINT32 point = 0; point < made->count; ++point) {
			made->points[point].x = take_float(&from);
			made->points[point].y = take_float(&from);
			made->points[point].shape = (BYTE)take(&from, 1);
		}
	}
	return from.bad ? XACT_INVALID_DATA : S_OK;
}

static HRESULT read_presets(settings *out, reader from, UINT32 offset, UINT32 parameters, UINT32 parameter_count)
{
	UINT32 used = 0;
	if (!out->preset_count)
		return S_OK;
	go_to(&from, offset);
	if (!(out->presets = arena_take(&out->memory, out->preset_count * sizeof *out->presets)))
		return E_OUTOFMEMORY;
	for (UINT32 at = 0; at < out->preset_count; ++at) {
		out->presets[at].code = (UINT32)(from.at - from.start);
		skip(&from, 1);
		out->presets[at].count = (WORD)take(&from, 2);
		skip(&from, 2);
		used += out->presets[at].count;
	}
	if (from.bad || used > parameter_count)
		return XACT_INVALID_DATA;
	go_to(&from, parameters);
	for (UINT32 at = 0; at < out->preset_count; ++at) {
		preset *const made = out->presets + at;
		if (!(made->parameters = arena_take(&out->memory, made->count * sizeof *made->parameters)))
			return E_OUTOFMEMORY;
		for (UINT32 parameter = 0; parameter < made->count; ++parameter) {
			skip(&from, 1);
			made->parameters[parameter].value = take_float(&from);
			made->parameters[parameter].low = take_float(&from);
			made->parameters[parameter].high = take_float(&from);
			skip(&from, 2);
		}
	}
	return from.bad ? XACT_INVALID_DATA : S_OK;
}

BOOL has_right_sum(const BYTE *data, UINT32 size)
{
	UINT32 sum = 0xffff;
	for (UINT32 at = SUMMED_FROM; at < size; ++at) {
		sum ^= data[at];
		for (int bit = 0; bit < 8; ++bit)
			sum = sum & 1 ? sum >> 1 ^ 0x8408 : sum >> 1;
	}
	return size > SUMMED_FROM && (sum ^ 0xffff) == (data[SUM_AT] | (UINT32)data[SUM_AT + 1] << 8);
}

/* Settings of any version and for any machine are taken. */
HRESULT read_settings(settings *out, const void *data, UINT32 size)
{
	UINT32 offsets[11];
	BYTE *const copy = arena_take(&out->memory, size);
	if (!copy)
		return E_OUTOFMEMORY;
	memcpy(copy, data, size);
	reader from = {copy, copy, copy + size, FALSE};
	const UINT32 magic = take(&from, 4);
	skip(&from, 2);
	const UINT32 tool = take(&from, 2);
	/* The sum, when it was made, and for which machine. */
	skip(&from, 2 + 8 + 1);
	out->category_count = (WORD)take(&from, 2);
	out->variable_count = (WORD)take(&from, 2);
	skip(&from, 4);
	out->curve_count = (WORD)take(&from, 2);
	out->preset_count = (WORD)take(&from, 2);
	const UINT32 parameter_count = take(&from, 2);
	for (UINT32 at = 0; at < ARRAYSIZE(offsets); ++at)
		offsets[at] = take(&from, 4);
	if (from.bad || magic != SETTINGS_MAGIC || tool != SETTINGS_TOOL || !has_right_sum(copy, size))
		return XACT_INVALID_DATA;
	enum { CATEGORIES, VARIABLES, CATEGORY_NAMES = 3, VARIABLE_NAMES = 5, CURVES = 8, PRESETS, PARAMETERS };
	HRESULT status = read_categories(out, from, offsets[CATEGORIES], offsets[CATEGORY_NAMES]);
	if (SUCCEEDED(status))
		status = read_variables(out, from, offsets[VARIABLES], offsets[VARIABLE_NAMES]);
	if (SUCCEEDED(status))
		status = read_curves(out, from, offsets[CURVES]);
	if (SUCCEEDED(status))
		status = read_presets(out, from, offsets[PRESETS], offsets[PARAMETERS], parameter_count);
	return status;
}

float category_volume(const settings *from, UINT32 index)
{
	float volume = 1;
	/* A category whose parents went round in a circle would never end. */
	for (UINT32 steps = 0; index < from->category_count && steps < from->category_count; ++steps) {
		volume *= from->categories[index].volume * from->categories[index].wanted;
		index = from->categories[index].parent;
	}
	return volume;
}

BOOL category_within(const settings *from, UINT32 index, UINT32 outer)
{
	for (UINT32 steps = 0; index < from->category_count && steps < from->category_count; ++steps) {
		if (index == outer)
			return TRUE;
		index = from->categories[index].parent;
	}
	return FALSE;
}
