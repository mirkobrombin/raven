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

static HRESULT WINAPI style_band(IDirectMusicStyle8 *self, WCHAR *name, IDirectMusicBand **out)
{
	const style *const mine = of_style(self);
	DWORD index;
	if (!name || !out)
		return E_POINTER;
	for (index = 0; index < mine->band_count; ++index)
		if (!lstrcmpW(mine->bands[index]->thing.about.wszName, name))
			return hand_band(mine->bands[index], out);
	return hand_band(NULL, out);
}

static HRESULT WINAPI style_name_band(IDirectMusicStyle8 *self, DWORD index, WCHAR *out)
{
	return index < of_style(self)->band_count ? name_out(of_style(self)->bands[index]->thing.about.wszName, out) : S_FALSE;
}

static HRESULT WINAPI style_usual_band(IDirectMusicStyle8 *self, IDirectMusicBand **out)
{
	return out ? hand_band(of_style(self)->band_count ? of_style(self)->bands[0] : NULL, out) : E_POINTER;
}

static const pattern *motif_at(const style *self, DWORD number)
{
	DWORD index;
	for (index = 0; index < self->pattern_count; ++index)
		if (self->patterns[index].motif && !number--)
			return &self->patterns[index];
	return NULL;
}

static HRESULT WINAPI style_name_motif(IDirectMusicStyle8 *self, DWORD index, WCHAR *out)
{
	const pattern *const found = motif_at(of_style(self), index);
	return found ? name_out(found->name, out) : S_FALSE;
}

typedef struct {
	MUSIC_TIME time;
	style *style;
	/* The pattern of a motif; NULL lets the commands of the segment choose. */
	const pattern *pattern;
} style_item;

static HRESULT WINAPI style_motif(IDirectMusicStyle8 *self, WCHAR *name, IDirectMusicSegment **out)
{
	style *const mine = of_style(self);
	style_item item = {0, mine, NULL};
	IDirectMusicTrack *track;
	segment *made;
	DWORD index;
	if (!name || !out)
		return E_POINTER;
	*out = NULL;
	for (index = 0; (item.pattern = motif_at(mine, index)) && lstrcmpW(item.pattern->name, name); ++index)
		;
	if (!item.pattern)
		return S_FALSE;
	if (!(made = make_segment()))
		return E_OUTOFMEMORY;
	made->length = length_of(item.pattern);
	made->repeats = item.pattern->settings.dwRepeats;
	made->start = item.pattern->settings.mtPlayStart;
	made->loop_start = item.pattern->settings.mtLoopStart;
	made->loop_end = item.pattern->settings.mtLoopEnd;
	made->resolution = item.pattern->settings.dwResolution;
	if (item.pattern->band && (track = make_track(&CLSID_DirectMusicBandTrack))) {
		const band_item first = {0, 0, item.pattern->band};
		thing_reference(&first.band->thing);
		add_item(track, &first);
		add_track(made, track, 1, DMUS_TRACKCONFIG_DEFAULT);
		IDirectMusicTrack_Release(track);
	}
	if ((track = make_track(&CLSID_DirectMusicStyleTrack))) {
		thing_reference(&mine->thing);
		add_item(track, &item);
		add_track(made, track, 1, DMUS_TRACKCONFIG_DEFAULT);
		IDirectMusicTrack_Release(track);
	}
	*out = (IDirectMusicSegment *)made;
	return S_OK;
}

static HRESULT WINAPI style_usual_map(IDirectMusicStyle8 *self, IDirectMusicChordMap **out)
{
	(void)self;
	return out ? (*out = NULL, S_FALSE) : E_POINTER;
}

static HRESULT WINAPI style_name_map(IDirectMusicStyle8 *self, DWORD index, WCHAR *out)
{
	(void)self, (void)index, (void)out;
	return S_FALSE;
}

static HRESULT WINAPI style_map(IDirectMusicStyle8 *self, WCHAR *name, IDirectMusicChordMap **out)
{
	(void)name;
	return style_usual_map(self, out);
}

static void signature_of(const style *self, DMUS_TIMESIGNATURE *out)
{
	out->mtTime = 0;
	out->bBeatsPerMeasure = self->about.timeSig.bBeatsPerMeasure;
	out->bBeat = self->about.timeSig.bBeat;
	out->wGridsPerBeat = self->about.timeSig.wGridsPerBeat;
}

static HRESULT WINAPI style_signature(IDirectMusicStyle8 *self, DMUS_TIMESIGNATURE *out)
{
	if (!out)
		return E_POINTER;
	signature_of(of_style(self), out);
	return S_OK;
}

/* What a command asks of a pattern, as bits; an ordinary groove is none of them. */
static WORD embellishment_of(BYTE command)
{
	switch (command) {
	case DMUS_COMMANDT_FILL: return 1;
	case DMUS_COMMANDT_INTRO: return 2;
	case DMUS_COMMANDT_BREAK: return 4;
	case DMUS_COMMANDT_END: return 8;
	case DMUS_COMMANDT_ENDANDINTRO: return 10;
	default: return 0;
	}
}

static BOOL pattern_fits(const pattern *self, WORD embellishment, DWORD level)
{
	return !self->motif && (embellishment ? self->about.wEmbellishment & embellishment : !self->about.wEmbellishment) &&
		level >= self->about.bGrooveBottom && level <= self->about.bGrooveTop;
}

static HRESULT WINAPI style_embellishment(IDirectMusicStyle8 *self, DWORD type, DWORD level, DWORD *shortest, DWORD *longest)
{
	const style *const mine = of_style(self);
	DWORD index;
	if (!shortest || !longest)
		return E_POINTER;
	*shortest = *longest = 0;
	for (index = 0; index < mine->pattern_count; ++index) {
		const DWORD measures = mine->patterns[index].about.wNbrMeasures;
		if (!pattern_fits(&mine->patterns[index], embellishment_of((BYTE)type), level))
			continue;
		*shortest = *shortest ? min(*shortest, measures) : measures;
		*longest = max(*longest, measures);
	}
	return *longest ? S_OK : S_FALSE;
}

static HRESULT WINAPI style_tempo(IDirectMusicStyle8 *self, double *out) { return out ? (*out = of_style(self)->about.dblTempo, S_OK) : E_POINTER; }

static HRESULT WINAPI style_name_pattern(IDirectMusicStyle8 *self, DWORD number, DWORD type, WCHAR *out)
{
	const style *const mine = of_style(self);
	DWORD index;
	for (index = 0; index < mine->pattern_count; ++index)
		if (mine->patterns[index].motif == (type == DMUS_STYLET_MOTIF) && !number--)
			return name_out(mine->patterns[index].name, out);
	return S_FALSE;
}

static IDirectMusicStyle8Vtbl style_table = {IDENTITY(IDirectMusicStyle8), style_band, style_name_band, style_usual_band, style_name_motif, style_motif,
	style_usual_map, style_name_map, style_map, style_signature, style_embellishment, style_tempo, style_name_pattern};

static void destroy_style(thing *self) { empty_style((style *)self); }

static const IID *const style_faces[] = {&IID_IDirectMusicStyle, &IID_IDirectMusicStyle8, NULL};
static const kind style_object = {&CLSID_DirectMusicStyle, style_faces, load_style, destroy_style, NULL};

HRESULT new_style(REFIID iid, void **out) { return hand_out(new_thing(sizeof(style), &style_object, &style_table), iid, out); }

/* ---- the track ---- */

/* The pattern that a state plays now. */
typedef struct {
	const pattern *pattern;
	style *style;
	MUSIC_TIME from, to;
	/* The variation of each part, for the first 64 of them. */
	BYTE variations[64];
	DWORD seed;
} performing;

static DWORD roll(performing *self, DWORD count)
{
	self->seed = self->seed * 1103515245 + 12345;
	return count ? (self->seed >> 16) % count : 0;
}

static HRESULT load_styles(thing *thing, const chunk *whole, IDirectMusicLoader *loader)
{
	track *const self = (track *)thing;
	chunk one, inner;
	DWORD at = 0;
	HRESULT result = S_OK;
	if (whole->type != DMUS_FOURCC_STYLE_TRACK_LIST)
		return DMUS_E_CHUNKNOTFOUND;
	clear_items(self);
	while (next_chunk(whole, &at, &one)) {
		style_item item = {0};
		IDirectMusicStyle *face = NULL;
		if (one.type != DMUS_FOURCC_STYLE_REF_LIST)
			continue;
		if (find_chunk(&one, DMUS_FOURCC_TIME_STAMP_CHUNK, 0, &inner))
			read_struct(&inner, &item.time, sizeof item.time);
		if (find_chunk(&one, FOURCC_LIST, DMUS_FOURCC_REF_LIST, &inner))
			load_reference(&inner, loader, &IID_IDirectMusicStyle, (void **)&face);
		if ((item.style = known(face, &style_object)))
			put_item(self, &item);
		else {
			if (face)
				IDirectMusicStyle_Release(face);
			result = DMUS_S_PARTIALLOAD;
		}
	}
	return result;
}

/* Picks what is played from a place on. */
static void choose(track *self, performing *memory, MUSIC_TIME at, const playing *how)
{
	const DWORD group = ~0u;
	const performance *const whole = how->performance;
	DMUS_COMMAND_PARAM command = {.bGrooveLevel = 1};
	MUSIC_TIME change = 0;
	const style_item *const item = item_at(self, at, &change);
	BYTE locked[256] = {0};
	DWORD index, fitting = 0, chosen;
	int level;
	WORD embellishment;
	memory->pattern = NULL;
	memory->from = at;
	memory->to = change ? at + change : FOREVER;
	if (!item)
		return;
	memory->style = item->style;
	if (item->pattern) {
		memory->pattern = item->pattern;
	} else {
		IDirectMusicPerformance_GetParam(face_of(how->performance), &GUID_CommandParam, group, 0, how->offset + at, NULL, &command);
		level = max(1, min(100, command.bGrooveLevel + whole->master_groove));
		embellishment = embellishment_of(command.bCommand);
		/* A style without what a command asks for goes on with its groove. */
		for (;;) {
			for (index = 0; index < item->style->pattern_count; ++index)
				fitting += pattern_fits(&item->style->patterns[index], embellishment, (DWORD)level);
			if (fitting || !embellishment)
				break;
			embellishment = 0;
		}
		if (!fitting) {
			memory->to = min(memory->to, at + measure_in(&item->style->about.timeSig));
			return;
		}
		chosen = roll(memory, fitting);
		for (index = 0; index < item->style->pattern_count; ++index)
			if (pattern_fits(&item->style->patterns[index], embellishment, (DWORD)level) && !chosen--)
				memory->pattern = &item->style->patterns[index];
	}
	memory->to = min(memory->to, at + length_of(memory->pattern));
	for (index = 0; index < memory->pattern->count && index < sizeof memory->variations; ++index) {
		const DMUS_IO_PARTREF *const named = &memory->pattern->parts[index].about;
		const DWORD *const choices = item->style->parts[memory->pattern->parts[index].part].about.dwVariationChoices;
		DWORD count = 0, number;
		for (number = 0; number < VARIATIONS; ++number)
			count += choices[number] != 0;
		chosen = roll(memory, count);
		for (number = 0; number < VARIATIONS - 1 && (!choices[number] || chosen--); ++number)
			;
		if (!count)
			number = 0;
		/* Parts of the same lock take the same one. */
		if (named->bVariationLockID && locked[named->bVariationLockID])
			number = locked[named->bVariationLockID] - 1u;
		else if (named->bVariationLockID)
			locked[named->bVariationLockID] = (BYTE)(number + 1);
		memory->variations[index] = (BYTE)number;
	}
}

static void play_part(performing *memory, DWORD index, MUSIC_TIME from, MUSIC_TIME to, const playing *how)
{
	const DMUS_IO_PARTREF *const named = &memory->pattern->parts[index].about;
	const part *const part = &memory->style->parts[memory->pattern->parts[index].part];
	const DMUS_TIMESIGNATURE signature = {0, part->about.timeSig.bBeatsPerMeasure, part->about.timeSig.bBeat, part->about.timeSig.wGridsPerBeat};
	const MUSIC_TIME length = measure_of(&signature) * max(part->about.wNbrMeasures, 1);
	const DWORD variation = 1u << memory->variations[index];
	/* A part that is shorter than its pattern is repeated. */
	MUSIC_TIME base = memory->from + (from - memory->from) / length * length;
	for (; base < to; base += length) {
		DWORD number;
		for (number = 0; number < part->count; ++number) {
			const DMUS_IO_STYLENOTE *const note = &part->notes[number];
			const MUSIC_TIME at = base + note->mtGridStart;
			DWORD channel = named->dwPChannel;
			DMUS_NOTE_PMSG *message;
			DMUS_CHORD_KEY chord = {.bSubChordCount = 1, .dwScale = 0xab5ab5, .SubChordList = {{0x91, 0xab5ab5, 0xfff, 0xffffffff, 0, 0}}};
			const BYTE mode = note->bPlayModeFlags ? note->bPlayModeFlags : part->about.bPlayModeFlags;
			int velocity;
			BYTE pitch;
			if (!(note->dwVariation & variation) || at < from || at >= to || !place_channel(how, at, &channel))
				continue;
			IDirectMusicPerformance_GetParam(face_of(how->performance), &GUID_ChordParam, ~0u, 0, how->offset + at, NULL, &chord);
			if (note_of(note->wMusicValue, &chord, mode, named->bSubChordLevel, &pitch) != S_OK || chord.bFlags & DMUS_CHORDKEYF_SILENT ||
				!(message = track_message(how->state, DMUS_PMSGT_NOTE, sizeof *message, how->id, max(how->offset + at + note->nTimeOffset, how->state->start), channel)))
				continue;
			velocity = note->bVelocity + (int)roll(memory, note->bVelRange + 1u) - note->bVelRange / 2;
			message->mtDuration = note->mtDuration;
			message->wMusicValue = note->wMusicValue;
			message->bMidiValue = pitch;
			message->bVelocity = (BYTE)max(1, min(127, velocity));
			message->bFlags = DMUS_NOTEF_NOTEON;
			message->bPlayModeFlags = mode;
			message->bSubChordLevel = named->bSubChordLevel;
			message->nOffset = note->nTimeOffset;
			if (FAILED(send_message(how->performance, (DMUS_PMSG *)message)))
				drop_message((DMUS_PMSG *)message);
		}
		for (number = 0; number < part->curve_count; ++number) {
			const DMUS_IO_STYLECURVE *const curve = &part->curves[number];
			const MUSIC_TIME at = base + curve->mtGridStart;
			DWORD channel = named->dwPChannel;
			DMUS_CURVE_PMSG *message;
			if (!(curve->dwVariation & variation) || at < from || at >= to || !place_channel(how, at, &channel) ||
				!(message = track_message(how->state, DMUS_PMSGT_CURVE, sizeof *message, how->id, how->offset + at + curve->nTimeOffset, channel)))
				continue;
			message->mtDuration = curve->mtDuration;
			message->mtResetDuration = curve->mtResetDuration;
			message->nStartValue = curve->nStartValue;
			message->nEndValue = curve->nEndValue;
			message->nResetValue = curve->nResetValue;
			message->bType = curve->bEventType;
			message->bCurveShape = curve->bCurveShape;
			message->bCCData = curve->bCCData;
			message->bFlags = curve->bFlags;
			if (FAILED(send_message(how->performance, (DMUS_PMSG *)message)))
				drop_message((DMUS_PMSG *)message);
		}
	}
}

static void run_style(track *self, void *data, MUSIC_TIME from, MUSIC_TIME to, DWORD flags, const playing *how)
{
	performing *const memory = data;
	if (!memory->seed)
		memory->seed = GetTickCount() | 1;
	if (flags & (DMUS_TRACKF_START | DMUS_TRACKF_SEEK | DMUS_TRACKF_LOOP | DMUS_TRACKF_DIRTY))
		memory->to = from;
	while (from < to) {
		MUSIC_TIME end;
		DWORD index;
		if (from >= memory->to)
			choose(self, memory, from, how);
		end = min(to, memory->to);
		for (index = 0; memory->pattern && index < memory->pattern->count && index < sizeof memory->variations; ++index)
			play_part(memory, index, from, end, how);
		from = end;
	}
}

static HRESULT get_style(track *self, REFGUID type, MUSIC_TIME time, MUSIC_TIME *next, void *param)
{
	const style_item *const item = item_at(self, time, next);
	if (!param)
		return E_POINTER;
	if (!item)
		return DMUS_E_NOT_FOUND;
	if (same(type, &GUID_TimeSignature)) {
		signature_of(item->style, param);
		((DMUS_TIMESIGNATURE *)param)->mtTime = item->time - time;
		return S_OK;
	}
	thing_reference(&item->style->thing);
	*(IDirectMusicStyle **)param = (IDirectMusicStyle *)item->style;
	return S_OK;
}

static HRESULT set_style(track *self, REFGUID type, MUSIC_TIME time, void *param)
{
	style_item item = {time, known(param, &style_object), NULL};
	if (!same(type, &GUID_IDirectMusicStyle))
		return DMUS_E_SET_UNSUPPORTED;
	if (!item.style)
		return param ? E_INVALIDARG : E_POINTER;
	thing_reference(&item.style->thing);
	return put_item(self, &item);
}

static BOOL keep_style(void *item)
{
	thing_reference(&((style_item *)item)->style->thing);
	return TRUE;
}

static void drop_style(void *item) { thing_release(&((style_item *)item)->style->thing); }

static const GUID *const style_params[] = {&GUID_IDirectMusicStyle, &GUID_TimeSignature, NULL};
const track_kind style_kind = {.kind = {.identity = &CLSID_DirectMusicStyleTrack, .load = load_styles}, .size = sizeof(style_item), .lasting = TRUE,
	.memory = sizeof(performing), .run = run_style, .params = style_params, .get = get_style, .set = set_style, .keep = keep_style, .drop = drop_style};

/* ---- chord maps ---- */

typedef struct {
	thing thing;
	DWORD scale;
} chord_map;

static HRESULT WINAPI map_scale(IDirectMusicChordMap *self, DWORD *out) { return out ? (*out = ((chord_map *)self)->scale, S_OK) : E_POINTER; }

static IDirectMusicChordMapVtbl map_table = {IDENTITY(IDirectMusicChordMap), map_scale};

static HRESULT load_map(thing *self, const chunk *whole, IDirectMusicLoader *loader)
{
	DMUS_IO_CHORDMAP header;
	chunk part;
	(void)loader;
	if (whole->type != DMUS_FOURCC_CHORDMAP_FORM || !find_chunk(whole, DMUS_FOURCC_IOCHORDMAP_CHUNK, 0, &part))
		return DMUS_E_CHUNKNOTFOUND;
	read_struct(&part, &header, sizeof header);
	((chord_map *)self)->scale = header.dwScalePattern;
	return S_OK;
}

static const IID *const map_faces[] = {&IID_IDirectMusicChordMap, NULL};
static const kind map_kind = {&CLSID_DirectMusicChordMap, map_faces, load_map, NULL, NULL};

HRESULT new_chord_map(REFIID iid, void **out) { return hand_out(new_thing(sizeof(chord_map), &map_kind, &map_table), iid, out); }
