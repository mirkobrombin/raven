/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: styles, whose patterns make music that follows the chords and commands of a segment, and the track that plays them. */
#include "track.h"

enum { VARIATIONS = 32 };

typedef struct {
	DMUS_IO_STYLEPART about;
	DMUS_IO_STYLENOTE *notes;
	DWORD count;
	DMUS_IO_STYLECURVE *curves;
	DWORD curve_count;
} part;

typedef struct {
	DMUS_IO_PATTERN about;
	WCHAR name[DMUS_MAX_NAME];
	/* The parts by their places in the style. */
	struct { DMUS_IO_PARTREF about; DWORD part; } *parts;
	DWORD count;
	BOOL motif;
	DMUS_IO_MOTIFSETTINGS settings;
	band *band;
} pattern;

typedef struct {
	thing thing;
	DMUS_IO_STYLE about;
	part *parts;
	DWORD part_count;
	pattern *patterns;
	DWORD pattern_count;
	band **bands;
	DWORD band_count;
} style;

static style *of_style(IDirectMusicStyle8 *self) { return (style *)self; }

static MUSIC_TIME measure_in(const DMUS_IO_TIMESIG *about)
{
	const DMUS_TIMESIGNATURE signature = {0, about->bBeatsPerMeasure, about->bBeat, about->wGridsPerBeat};
	return measure_of(&signature);
}

static MUSIC_TIME length_of(const pattern *self) { return measure_in(&self->about.timeSig) * max(self->about.wNbrMeasures, 1); }

/* ---- files ---- */

/* The items of a chunk in an array of structures of our size. */
static void *read_items(const chunk *from, DWORD size, DWORD *count)
{
	const BYTE *items;
	DWORD step, index;
	BYTE *made;
	*count = items_of(from, &step, &items);
	if (!*count || !(made = LocalAlloc(LPTR, (SIZE_T)*count * size))) {
		*count = 0;
		return NULL;
	}
	for (index = 0; index < *count; ++index)
		memcpy(made + index * size, items + index * step, min(step, size));
	return made;
}

static void read_part(part *out, const chunk *list)
{
	chunk one;
	if (find_chunk(list, DMUS_FOURCC_PART_CHUNK, 0, &one))
		read_struct(&one, &out->about, sizeof out->about);
	if (find_chunk(list, DMUS_FOURCC_NOTE_CHUNK, 0, &one))
		out->notes = read_items(&one, sizeof *out->notes, &out->count);
	if (find_chunk(list, DMUS_FOURCC_CURVE_CHUNK, 0, &one))
		out->curves = read_items(&one, sizeof *out->curves, &out->curve_count);
}

static DWORD count_of(const chunk *parent, FOURCC type)
{
	chunk one;
	DWORD at = 0, count = 0;
	while (next_chunk(parent, &at, &one))
		count += one.type == type;
	return count;
}

static void read_pattern(const style *self, pattern *out, const chunk *list, IDirectMusicLoader *loader)
{
	DMUS_OBJECTDESC about = {.dwSize = sizeof about};
	chunk one, inner;
	DWORD at = 0;
	if (find_chunk(list, DMUS_FOURCC_PATTERN_CHUNK, 0, &one))
		read_struct(&one, &out->about, sizeof out->about);
	read_about(list, &about);
	lstrcpyW(out->name, about.wszName);
	if ((out->motif = find_chunk(list, DMUS_FOURCC_MOTIFSETTINGS_CHUNK, 0, &one)))
		read_struct(&one, &out->settings, sizeof out->settings);
	if (find_chunk(list, FOURCC_RIFF, DMUS_FOURCC_BAND_FORM, &one))
		out->band = read_band(&one, loader);
	if (!(out->parts = LocalAlloc(LPTR, (count_of(list, DMUS_FOURCC_PARTREF_LIST) + 1) * sizeof *out->parts)))
		return;
	while (next_chunk(list, &at, &one)) {
		DMUS_IO_PARTREF named;
		DWORD index;
		if (one.type != DMUS_FOURCC_PARTREF_LIST || !find_chunk(&one, DMUS_FOURCC_PARTREF_CHUNK, 0, &inner))
			continue;
		read_struct(&inner, &named, sizeof named);
		/* Before DirectX 8 a channel was a word earlier in the structure. */
		if (inner.size < sizeof named)
			named.dwPChannel = named.wLogicalPartID;
		for (index = 0; index < self->part_count && !same(&self->parts[index].about.guidPartID, &named.guidPartID); ++index)
			;
		if (index == self->part_count)
			continue;
		out->parts[out->count].about = named;
		out->parts[out->count++].part = index;
	}
}

static void empty_style(style *self)
{
	while (self->part_count) {
		LocalFree(self->parts[--self->part_count].notes);
		LocalFree(self->parts[self->part_count].curves);
	}
	while (self->pattern_count) {
		LocalFree(self->patterns[--self->pattern_count].parts);
		if (self->patterns[self->pattern_count].band)
			thing_release(&self->patterns[self->pattern_count].band->thing);
	}
	while (self->band_count)
		thing_release(&self->bands[--self->band_count]->thing);
	LocalFree(self->parts);
	LocalFree(self->patterns);
	LocalFree(self->bands);
	self->parts = NULL;
	self->patterns = NULL;
	self->bands = NULL;
}

static HRESULT load_style(thing *thing, const chunk *whole, IDirectMusicLoader *loader)
{
	style *const self = (style *)thing;
	chunk one;
	DWORD at;
	if (whole->type != DMUS_FOURCC_STYLE_FORM || !find_chunk(whole, DMUS_FOURCC_STYLE_CHUNK, 0, &one))
		return DMUS_E_CHUNKNOTFOUND;
	empty_style(self);
	read_struct(&one, &self->about, sizeof self->about);
	self->parts = LocalAlloc(LPTR, (count_of(whole, DMUS_FOURCC_PART_LIST) + 1) * sizeof *self->parts);
	self->patterns = LocalAlloc(LPTR, (count_of(whole, DMUS_FOURCC_PATTERN_LIST) + 1) * sizeof *self->patterns);
	self->bands = LocalAlloc(LPTR, (count_of(whole, DMUS_FOURCC_BAND_FORM) + 1) * sizeof *self->bands);
	if (!self->parts || !self->patterns || !self->bands)
		return E_OUTOFMEMORY;
	for (at = 0; next_chunk(whole, &at, &one);)
		if (one.type == DMUS_FOURCC_PART_LIST)
			read_part(&self->parts[self->part_count++], &one);
	for (at = 0; next_chunk(whole, &at, &one);) {
		if (one.type == DMUS_FOURCC_PATTERN_LIST)
			read_pattern(self, &self->patterns[self->pattern_count++], &one, loader);
		else if (one.type == DMUS_FOURCC_BAND_FORM && (self->bands[self->band_count] = read_band(&one, loader)))
			++self->band_count;
	}
	return S_OK;
}

/* ---- IDirectMusicStyle8 ---- */

static HRESULT name_out(const WCHAR *name, WCHAR *out)
{
	if (!out)
		return E_POINTER;
	lstrcpynW(out, name, DMUS_MAX_NAME);
	return S_OK;
}

static HRESULT hand_band(band *band, IDirectMusicBand **out)
{
	if (!(*out = (IDirectMusicBand *)band))
		return S_FALSE;
	thing_reference(&band->thing);
	return S_OK;
}
