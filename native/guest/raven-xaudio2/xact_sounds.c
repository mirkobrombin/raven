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
