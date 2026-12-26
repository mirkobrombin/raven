/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Reading a sound bank of XACT (an .xsb file): its cues, what each may play, and the tracks and events of its sounds. */
#include "xact_private.h"

#define SOUNDS_MAGIC 0x4b424453
#define SOUNDS_TOOL 43
#define FIRST_CONTENT 43
#define FOR_WINDOWS 1

#define SEPARATOR 0xff
#define BANK_NAME 64
enum { SOUND_HAS_TRACKS = 1, SOUND_HAS_CURVES = 2, TRACKS_HAVE_CURVES = 4, SOUND_MAY_HAVE_CURVES = 0x0e, SOUND_HAS_PRESETS = 0x10 };
enum { CUE_PLAYS_ONE = 4 };
enum { TABLE_OF_WAVES, TABLE_OF_SOUNDS, TABLE_OF_VARIABLE = 3, TABLE_OF_PLAIN_WAVES = 4 };

static HRESULT read_codes(xact_sound_bank *out, reader *from, codes *made)
{
	made->count = (BYTE)take(from, 1);
	if (!(made->codes = arena_take(&out->memory, made->count * sizeof *made->codes)))
		return E_OUTOFMEMORY;
	for (UINT32 at = 0; at < made->count; ++at)
		made->codes[at] = take(from, 4);
	return S_OK;
}

/* ---- events ---- */

static HRESULT one_wave(xact_sound_bank *out, reader *from, event *made)
{
	if (!(made->wave.choices = arena_take(&out->memory, sizeof *made->wave.choices)))
		return E_OUTOFMEMORY;
	made->wave.count = 1;
	made->wave.choices[0].wave = (WORD)take(from, 2);
	made->wave.choices[0].bank = (BYTE)take(from, 1);
	return S_OK;
}

static HRESULT some_waves(xact_sound_bank *out, reader *from, event *made)
{
	const UINT32 kind = take(from, 4);
	skip(from, 4);
	made->wave.count = (WORD)kind;
	made->wave.order = kind >> 16 & 7;
	made->wave.another_on_loop = kind >> 22 & 1;
	if (from->bad || !made->wave.count)
		return XACT_INVALID_DATA;
	if (!(made->wave.choices = arena_take(&out->memory, made->wave.count * sizeof *made->wave.choices)))
		return E_OUTOFMEMORY;
	for (UINT32 at = 0; at < made->wave.count; ++at) {
		choice *const each = made->wave.choices + at;
		each->wave = (WORD)take(from, 2);
		each->bank = (BYTE)take(from, 1);
		each->odds.low = (BYTE)take(from, 1);
		each->odds.weight = (BYTE)take(from, 1);
	}
	return S_OK;
}

/* What varies from one time to the next. The first version had a byte for it, and no filters. */
static void read_variations(reader *from, event *made, UINT32 content)
{
	made->wave.low_pitch = (SHORT)take(from, 2);
	made->wave.high_pitch = (SHORT)take(from, 2);
	made->wave.low_volume = volume_of(take(from, 1));
	made->wave.high_volume = volume_of(take(from, 1));
	if (content > FIRST_CONTENT) {
		made->wave.low_frequency = take_float(from);
		made->wave.high_frequency = take_float(from);
		made->wave.low_q = take_float(from);
		made->wave.high_q = take_float(from);
		made->wave.varies = (WORD)take(from, 2);
	} else {
		static const WORD meanings[] = {VARIES_VOLUME_BY, 0, VARIES_PITCH_BY, 0, VARIES_PITCH_AGAIN, VARIES_VOLUME_AGAIN, VARIES_PITCH, VARIES_VOLUME};
		const UINT32 bits = take(from, 1);
		for (UINT32 at = 0; at < ARRAYSIZE(meanings); ++at)
			if (bits >> at & 1)
				made->wave.varies |= meanings[at];
	}
}

static void read_value(reader *from, event *made)
{
	enum { IS_RAMP = 1, ADDS = 1, IS_RANDOM = 8 };
	if ((made->value.is_ramp = take(from, 1) & IS_RAMP)) {
		made->value.first = take_float(from);
		made->value.slope = take_float(from);
		skip(from, 4);
		made->value.duration = (WORD)take(from, 2);
		return;
	}
	const UINT32 flags = take(from, 1);
	made->value.adds = (flags & ADDS) != 0;
	made->value.is_random = (flags & IS_RANDOM) != 0;
	made->value.first = take_float(from);
	made->value.second = take_float(from);
	skip(from, 5);
	if (made->type == EVENT_PITCH_AGAIN || made->type == EVENT_VOLUME_AGAIN) {
		made->value.times = (WORD)take(from, 2);
		made->value.every = (WORD)take(from, 2);
	}
}

static HRESULT read_event(xact_sound_bank *out, reader *from, event *made, UINT32 content)
{
	const UINT32 about = take(from, 4);
	HRESULT status = S_OK;
	made->type = about & 0x1f;
	made->time = about >> 5 & 0xffff;
	made->random_time = (WORD)take(from, 2);
	if (take(from, 1) != SEPARATOR || from->bad)
		return XACT_INVALID_DATA;
	switch (made->type) {
	case EVENT_STOP: {
		const UINT32 flags = take(from, 1);
		made->stop.at_once = flags & 1;
		made->stop.whole_cue = flags >> 1 & 1;
		return S_OK;
	}
	case EVENT_WAVE:
	case EVENT_WAVE_VARIED:
		skip(from, 1);
		status = one_wave(out, from, made);
		made->wave.loops = (BYTE)take(from, 1);
		skip(from, 4);
		if (made->type == EVENT_WAVE_VARIED)
			read_variations(from, made, content);
		made->wave.last = XACT_NONE;
		return status;
	case EVENT_WAVES:
	case EVENT_WAVES_VARIED:
		skip(from, 1);
		made->wave.loops = (BYTE)take(from, 1);
		skip(from, 4);
		if (made->type == EVENT_WAVES_VARIED)
			read_variations(from, made, content);
		made->wave.last = XACT_NONE;
		return some_waves(out, from, made);
	case EVENT_PITCH:
	case EVENT_PITCH_AGAIN:
	case EVENT_VOLUME:
	case EVENT_VOLUME_AGAIN:
		read_value(from, made);
		return S_OK;
	case EVENT_MARKER:
	case EVENT_MARKER_AGAIN:
		made->marker.marker = take(from, 4);
		if (made->type == EVENT_MARKER_AGAIN) {
			made->marker.times = (WORD)take(from, 2);
			made->marker.every = (WORD)take(from, 2);
		}
		return S_OK;
	default:
		return XACT_INVALID_DATA;
	}
}

/* ---- sounds ---- */

/* A sound that is but one wave of a bank. */
static HRESULT plain_sound(xact_sound_bank *out, sound *made, UINT32 wave, UINT32 bank)
{
	event *const only = arena_take(&out->memory, sizeof *only);
	if (!only || !(made->tracks = arena_take(&out->memory, sizeof *made->tracks)) || !(only->wave.choices = arena_take(&out->memory, sizeof *only->wave.choices)))
		return E_OUTOFMEMORY;
	made->track_count = 1;
	made->tracks[0].volume = 1;
	made->tracks[0].filter = NO_FILTER;
	made->tracks[0].count = 1;
	made->tracks[0].events = only;
	only->type = EVENT_WAVE;
	only->wave.count = 1;
	only->wave.last = XACT_NONE;
	only->wave.choices[0].wave = (WORD)wave;
	only->wave.choices[0].bank = (BYTE)bank;
	return S_OK;
}

static HRESULT read_tracks(xact_sound_bank *out, reader *from, sound *made, UINT32 content)
{
	HRESULT status = S_OK;
	for (UINT32 at = 0; at < made->track_count && SUCCEEDED(status); ++at) {
		track *const each = made->tracks + at;
		reader events = *from;
		each->volume = volume_of(take(from, 1));
		events.bad = from->bad;
		go_to(&events, take(from, 4));
		each->filter = NO_FILTER;
		if (content > FIRST_CONTENT) {
			const UINT32 filter = take(from, 2);
			if (filter & 1)
				each->filter = filter >> 1 & 3;
			each->q = (BYTE)(filter >> 8);
			each->frequency = (WORD)take(from, 2);
		}
		each->count = (BYTE)take(&events, 1);
		if (from->bad || events.bad)
			return XACT_INVALID_DATA;
		if (!(each->events = arena_take(&out->memory, each->count * sizeof *each->events)))
			return E_OUTOFMEMORY;
		for (UINT32 number = 0; number < each->count && SUCCEEDED(status); ++number)
			status = read_event(out, &events, each->events + number, content);
		if (events.bad)
			status = XACT_INVALID_DATA;
	}
	return status;
}

static HRESULT read_sound(xact_sound_bank *out, reader *from, sound *made, UINT32 content)
{
	HRESULT status = S_OK;
	made->code = (UINT32)(from->at - from->start);
	const UINT32 flags = take(from, 1);
	made->category = (WORD)take(from, 2);
	made->volume = volume_of(take(from, 1));
	made->pitch = (SHORT)take(from, 2);
	made->priority = (BYTE)take(from, 1);
	const UINT32 length = take(from, 2);
	if (flags & SOUND_HAS_TRACKS) {
		made->track_count = (BYTE)take(from, 1);
		if (!(made->tracks = arena_take(&out->memory, made->track_count * sizeof *made->tracks)))
			return E_OUTOFMEMORY;
	} else {
		const UINT32 wave = take(from, 2);
		status = plain_sound(out, made, wave, take(from, 1));
	}
	if (flags & SOUND_MAY_HAVE_CURVES) {
		skip(from, 2);
		if (SUCCEEDED(status) && flags & SOUND_HAS_CURVES)
			status = read_codes(out, from, &made->curves);
		for (UINT32 at = 0; at < made->track_count && SUCCEEDED(status) && flags & TRACKS_HAVE_CURVES; ++at)
			status = read_codes(out, from, &made->tracks[at].curves);
	}
	if (SUCCEEDED(status) && flags & SOUND_HAS_PRESETS) {
		skip(from, 2);
		status = read_codes(out, from, &made->presets);
	}
	if (SUCCEEDED(status) && flags & SOUND_HAS_TRACKS)
		status = read_tracks(out, from, made, content);
	/* The events of its tracks may come before the next sound. */
	if (length && !from->bad)
		go_to(from, made->code + length);
	return FAILED(status) ? status : from->bad ? XACT_INVALID_DATA : S_OK;
}

static sound *sound_of(const xact_sound_bank *from, UINT32 code)
{
	for (UINT32 at = 0; at < from->sound_count; ++at)
		if (from->sounds[at].code == code)
			return from->sounds + at;
	return NULL;
}

/* ---- cues ---- */

static HRESULT read_table(xact_sound_bank *out, reader from, cue_data *cue, UINT32 offset)
{
	HRESULT status = S_OK;
	go_to(&from, offset);
	const UINT32 about = take(&from, 4), kind = about >> 19 & 7;
	skip(&from, 2);
	cue->variable = (WORD)take(&from, 2);
	cue->order = about >> 16 & 7;
	cue->count = (WORD)about;
	cue->interactive = kind == TABLE_OF_VARIABLE;
	if (!cue->interactive)
		cue->variable = XACT_NONE;
	if (from.bad || !cue->count)
		return XACT_INVALID_DATA;
	if (!(cue->choices = arena_take(&out->memory, cue->count * sizeof *cue->choices)))
		return E_OUTOFMEMORY;
	for (UINT32 at = 0; at < cue->count && SUCCEEDED(status); ++at) {
		cue_choice *const each = cue->choices + at;
		if (kind == TABLE_OF_WAVES || kind == TABLE_OF_PLAIN_WAVES) {
			const UINT32 wave = take(&from, 2), bank = take(&from, 1);
			if (!(each->sound = arena_take(&out->memory, sizeof *each->sound)))
				return E_OUTOFMEMORY;
			each->sound->category = XACT_NONE;
			each->sound->volume = 1;
			status = plain_sound(out, each->sound, wave, bank);
			each->odds.low = kind == TABLE_OF_WAVES ? (BYTE)take(&from, 1) : 0;
			each->odds.weight = kind == TABLE_OF_WAVES ? (BYTE)take(&from, 1) : 0xff;
			continue;
		}
		if (kind != TABLE_OF_SOUNDS && kind != TABLE_OF_VARIABLE)
			return XACT_INVALID_DATA;
		if (!(each->sound = sound_of(out, take(&from, 4))))
			return XACT_INVALID_DATA;
		if (cue->interactive) {
			each->low = take_float(&from);
			each->high = take_float(&from);
			each->linger = take(&from, 4);
		} else {
			each->odds.low = (BYTE)take(&from, 1);
			each->odds.weight = (BYTE)take(&from, 1);
		}
	}
	return FAILED(status) ? status : from.bad ? XACT_INVALID_DATA : S_OK;
}

static HRESULT read_cues(xact_sound_bank *out, reader from, UINT32 offset, UINT32 first, UINT32 count, BOOL whole)
{
	HRESULT status = S_OK;
	if (count)
		go_to(&from, offset);
	for (UINT32 at = first; at < first + count && SUCCEEDED(status); ++at) {
		cue_data *const made = out->cues + at;
		const UINT32 flags = take(&from, 1), code = take(&from, 4);
		made->limit = XACT_FOREVER;
		made->last = XACT_NONE;
		made->variable = XACT_NONE;
		if (whole) {
			skip(&from, 4);
			made->limit = (BYTE)take(&from, 1);
			made->fade_in = (WORD)take(&from, 2);
			made->fade_out = (WORD)take(&from, 2);
			made->behaviour = (BYTE)(take(&from, 1) >> 3);
		}
		if (from.bad)
			return XACT_INVALID_DATA;
		if (whole && !(flags & CUE_PLAYS_ONE)) {
			status = read_table(out, from, made, code);
			continue;
		}
		if (!(made->choices = arena_take(&out->memory, sizeof *made->choices)))
			return E_OUTOFMEMORY;
		made->count = 1;
		made->choices[0].odds.weight = 0xff;
		if (!(made->choices[0].sound = sound_of(out, code)))
			return XACT_INVALID_DATA;
	}
	return status;
}

static HRESULT read_names(xact_sound_bank *out, reader from, UINT32 table)
{
	go_to(&from, table);
	for (UINT32 at = 0; at < out->cue_count; ++at) {
		reader name = from;
		go_to(&name, take(&from, 4));
		skip(&from, 2);
		if (from.bad || name.bad || !memchr(name.at, 0, name.end - name.at))
			return XACT_INVALID_DATA;
		out->cues[at].name = (const char *)name.at;
	}
	return S_OK;
}

HRESULT read_sound_bank(xact_sound_bank *out, const void *data, UINT32 size)
{
	enum { PLAIN_CUES, WHOLE_CUES, NAMES, WAVE_BANKS = 6, NAME_TABLE = 8, SOUNDS, OFFSETS };
	UINT32 offsets[OFFSETS];
	BYTE *const copy = arena_take(&out->memory, size);
	if (!copy)
		return E_OUTOFMEMORY;
	memcpy(copy, data, size);
	reader from = {copy, copy, copy + size, FALSE};
	const UINT32 magic = take(&from, 4), content = take(&from, 2), tool = take(&from, 2);
	skip(&from, 2 + 8);
	const UINT32 platform = take(&from, 1);
	const UINT32 plain = take(&from, 2), whole = take(&from, 2);
	skip(&from, 2 + 2);
	out->wave_bank_count = (BYTE)take(&from, 1);
	out->sound_count = (WORD)take(&from, 2);
	skip(&from, 2 + 2);
	for (UINT32 at = 0; at < OFFSETS; ++at)
		offsets[at] = take(&from, 4);
	if (from.bad || magic != SOUNDS_MAGIC || content < FIRST_CONTENT || tool != SOUNDS_TOOL || platform != FOR_WINDOWS || !has_right_sum(copy, size) || plain + whole >= XACT_NONE)
		return XACT_INVALID_DATA;
	out->cue_count = (WORD)(plain + whole);
	out->cues = arena_take(&out->memory, out->cue_count * sizeof *out->cues);
	out->sounds = arena_take(&out->memory, out->sound_count * sizeof *out->sounds);
	out->wave_banks = arena_take(&out->memory, out->wave_bank_count * sizeof *out->wave_banks);
	if (!out->cues || !out->sounds || !out->wave_banks)
		return E_OUTOFMEMORY;
	go_to(&from, offsets[WAVE_BANKS]);
	for (UINT32 at = 0; at < out->wave_bank_count; ++at) {
		out->wave_banks[at] = (const char *)from.at;
		skip(&from, BANK_NAME);
		if (from.bad || !memchr(out->wave_banks[at], 0, BANK_NAME))
			return XACT_INVALID_DATA;
	}
	HRESULT status = S_OK;
	if (out->sound_count)
		go_to(&from, offsets[SOUNDS]);
	for (UINT32 at = 0; at < out->sound_count && SUCCEEDED(status); ++at)
		status = read_sound(out, &from, out->sounds + at, content);
	if (SUCCEEDED(status))
		status = read_cues(out, from, offsets[PLAIN_CUES], 0, plain, FALSE);
	if (SUCCEEDED(status))
		status = read_cues(out, from, offsets[WHOLE_CUES], plain, whole, TRUE);
	if (SUCCEEDED(status) && offsets[NAMES] != ~0u)
		status = read_names(out, from, offsets[NAME_TABLE]);
	return status;
}
