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
