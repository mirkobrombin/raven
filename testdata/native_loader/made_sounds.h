/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A small project of XACT made here as its tool would: the settings, a bank of sounds and a bank of waves. */
#pragma once
#include "../../native/guest/raven-xaudio2/xact_types.h"

#define NOWHERE 0xffffffffu
/* The tables that find a name have this many places; those of names of a letter and a digit follow one another from here. */
enum { PLACES = 16, NAME_STEP = 7 };

typedef struct made {
	BYTE data[0x18000];
	UINT32 size;
} made;

static void put(made *to, UINT32 value, UINT32 bytes)
{
	for (; bytes; --bytes, value >>= 8)
		to->data[to->size++] = (BYTE)value;
}
static void put_float(made *to, float value)
{
	union { float number; UINT32 bits; } both = {value};
	put(to, both.bits, 4);
}
static void put_text(made *to, const char *text, UINT32 size)
{
	for (UINT32 at = 0; at < size; ++at)
		to->data[to->size++] = *text ? *text++ : 0;
}
static void set(made *to, UINT32 at, UINT32 value)
{
	for (int byte = 0; byte < 4; ++byte, value >>= 8)
		to->data[at + byte] = (BYTE)value;
}

/* The sum of all that follows its place. */
static void seal(made *to)
{
	UINT32 sum = 0xffff;
	for (UINT32 at = 18; at < to->size; ++at) {
		sum ^= to->data[at];
		for (int bit = 0; bit < 8; ++bit)
			sum = sum & 1 ? sum >> 1 ^ 0x8408 : sum >> 1;
	}
	sum ^= 0xffff;
	to->data[8] = (BYTE)sum;
	to->data[9] = (BYTE)(sum >> 8);
}

/* The places in the table of names, those that share one linked through the names; then each name with the next of its place. */
static void put_names(made *to, UINT32 places_at, UINT32 names_at, UINT32 text_at, const char *const *names, const BYTE *places, UINT32 count)
{
	WORD first[PLACES], next[32];
	memset(first, 0xff, sizeof first);
	memset(next, 0xff, sizeof next);
	for (UINT32 at = count; at-- > 0;) {
		next[at] = first[places[at]];
		first[places[at]] = (WORD)at;
	}
	set(to, places_at, to->size);
	for (UINT32 at = 0; at < PLACES; ++at)
		put(to, first[at], 2);
	set(to, names_at, to->size);
	UINT32 text = to->size + count * 6;
	set(to, text_at, text);
	for (UINT32 at = 0; at < count; ++at) {
		put(to, text, 4);
		put(to, next[at], 2);
		text += lstrlenA(names[at]) + 1;
	}
	for (UINT32 at = 0; at < count; ++at)
		put_text(to, names[at], lstrlenA(names[at]) + 1);
}

/* ---- the settings ---- */

enum { VAR_PUBLIC = 1, VAR_READ_ONLY = 2, VAR_OF_CUE = 4, VAR_RESERVED = 8 };

static void make_settings(made *to)
{
	static const char *const categories[] = {"Global", "Default", "Music"};
	static const BYTE category_places[] = {13, 0, 9};
	static const char *const variables[] = {"NumCueInstances", "AttackTime", "ReleaseTime", "OrientationAngle", "DopplerPitchScalar", "SpeedOfSound", "Distance", "v1", "v2", "v3", "v4"};
	static const BYTE variable_places[] = {9, 10, 0, 1, 10, 11, 11, 14, 15, 0, 1};
	static const struct { BYTE flags; float first, low, high; } values[] = {{15, 0, 0, 1024}, {15, 0, 0, 15000}, {15, 0, 0, 15000}, {13, 0, -180, 180}, {13, 1, 0, 4}, {9, 343.5f, 0, 1000000},
		{13, 0, 0, 1000000}, {1, 10, 0, 100}, {5, 10, 0, 100}, {0, 10, 0, 100}, {3, 10, 0, 100}};
	to->size = 0;
	put(to, 0x46534758, 4);
	put(to, 46, 2);
	put(to, 42, 2);
	put(to, 0, 2);
	put(to, 0x0bb752a2, 4);
	put(to, 0x01dc0b0c, 4);
	put(to, 3, 1);
	put(to, ARRAYSIZE(categories), 2);
	put(to, ARRAYSIZE(variables), 2);
	put(to, PLACES, 2);
	put(to, PLACES, 2);
	put(to, 0, 2);
	put(to, 0, 2);
	put(to, 0, 2);
	const UINT32 offsets = to->size;
	for (int at = 0; at < 11; ++at)
		put(to, NOWHERE, 4);
	set(to, offsets, to->size);
	for (UINT32 at = 0; at < ARRAYSIZE(categories); ++at) {
		put(to, 0xff, 1);
		put(to, 0, 5);
		/* The second and the third are within the first. */
		put(to, at ? 0 : XACT_NONE, 2);
		put(to, 180, 1);
		put(to, at == 2 ? 3 : 2, 1);
	}
	set(to, offsets + 4, to->size);
	for (UINT32 at = 0; at < ARRAYSIZE(variables); ++at) {
		put(to, values[at].flags, 1);
		put_float(to, values[at].first);
		put_float(to, values[at].low);
		put_float(to, values[at].high);
	}
	put_names(to, offsets + 8, offsets + 12, offsets + 24, categories, category_places, ARRAYSIZE(categories));
	put_names(to, offsets + 16, offsets + 20, offsets + 28, variables, variable_places, ARRAYSIZE(variables));
	seal(to);
}

/* ---- the waves ---- */

/* 300 milliseconds of one channel, 200 of two, 400 of bytes, and ten blocks of ADPCM. */
enum { WAVE_MONO, WAVE_STEREO, WAVE_BYTES, WAVE_PACKED, WAVES };
#define PACKED_BLOCK 48

static const xact_wave_format wave_formats[WAVES] = {MAKE_FORMAT(WAVE_PCM, 1, 8000, 2, 1), MAKE_FORMAT(WAVE_PCM, 2, 44100, 4, 1), MAKE_FORMAT(WAVE_PCM, 1, 11025, 1, 0),
	MAKE_FORMAT(WAVE_ADPCM, 1, 44100, PACKED_BLOCK, 0)};
static const UINT32 wave_sizes[WAVES] = {4800, 35280, 4410, 700}, wave_samples[WAVES] = {2400, 8820, 4410, 1280};
static const char *const wave_names[WAVES] = {"mono", "stereo", "bytes", "packed"};

static void put_samples(made *to, UINT32 wave)
{
	for (UINT32 at = 0; at < wave_sizes[wave];) {
		if (wave == WAVE_BYTES) {
			put(to, at / 10 & 1 ? 0x90 : 0x70, 1);
			++at;
		} else if (wave == WAVE_PACKED) {
			/* The pair of the predictor, a step of sixteen, and no differences. */
			put(to, 0, 1);
			put(to, 16, 2);
			for (at += 3; at % 70; ++at)
				put(to, 0, 1);
		} else {
			put(to, at / 40 & 1 ? 1000 : -1000, 2);
			at += 2;
		}
	}
}

/* A bank that is streamed begins each wave at a sector. */
static void make_waves(made *to, UINT32 flags, UINT32 version)
{
	const UINT32 alignment = flags & BANK_STREAMING ? 2048 : 4;
	UINT32 at = 0;
	to->size = 0;
	put(to, WAVE_BANK_MAGIC, 4);
	put(to, version, 4);
	put(to, version == 46 ? 44 : version - 2, 4);
	const UINT32 segments = to->size;
	for (int number = 0; number < BANK_SEGMENTS * 2; ++number)
		put(to, 0, 4);
	set(to, segments, to->size);
	set(to, segments + 4, sizeof(xact_bank_data));
	put(to, flags, 4);
	put(to, WAVES, 4);
	put_text(to, "wb", WAVE_NAME);
	put(to, sizeof(xact_entry), 4);
	put(to, WAVE_NAME, 4);
	put(to, alignment, 4);
	put(to, 0, 4);
	put(to, 0x0bb752a2, 4);
	put(to, 0x01dc0b0c, 4);
	set(to, segments + 8, to->size);
	set(to, segments + 12, WAVES * sizeof(xact_entry));
	for (UINT32 wave = 0; wave < WAVES; ++wave) {
		put(to, wave_samples[wave] << 4, 4);
		put(to, wave_formats[wave], 4);
		put(to, at, 4);
		put(to, wave_sizes[wave], 4);
		/* The first has a loop in its middle. */
		put(to, wave ? 0 : 800, 4);
		put(to, wave ? 0 : 800, 4);
		at += (wave_sizes[wave] + alignment - 1) / alignment * alignment;
	}
	set(to, segments + 16, to->size);
	if (flags & BANK_HAS_NAMES) {
		set(to, segments + 24, to->size);
		set(to, segments + 28, WAVES * WAVE_NAME);
		for (UINT32 wave = 0; wave < WAVES; ++wave)
			put_text(to, wave_names[wave], WAVE_NAME);
	}
	while (to->size % alignment)
		put(to, 0, 1);
	const UINT32 begin = to->size;
	set(to, segments + 32, begin);
	set(to, segments + 36, at);
	for (UINT32 wave = 0; wave < WAVES; ++wave) {
		put_samples(to, wave);
		while ((to->size - begin) % alignment)
			put(to, 0, 1);
	}
}

/* ---- the sounds ---- */

/* What an event begins with: its type, when, and by how much that may change. */
static void put_event(made *to, UINT32 type, UINT32 time)
{
	put(to, type | time << 5 | 0x20000000, 4);
	put(to, 0, 2);
	put(to, 0xff, 1);
}
static void put_wave_event(made *to, UINT32 time, UINT32 wave, UINT32 loops)
{
	put_event(to, 1, time);
	put(to, 0x0c, 1);
	put(to, wave, 2);
	put(to, 0, 1);
	put(to, loops, 1);
	put(to, 0, 4);
}
static void put_waves_event(made *to, UINT32 order, UINT32 loops, const BYTE *waves, UINT32 count)
{
	put_event(to, 3, 0);
	put(to, 0x0c, 1);
	put(to, loops, 1);
	put(to, 0, 4);
	put(to, count | order << 16, 4);
	put(to, NOWHERE, 4);
	for (UINT32 at = 0; at < count; ++at) {
		put(to, waves[at], 2);
		put(to, 0, 2);
		put(to, 100, 1);
	}
}

/* A sound that is one wave, or the beginning of one with tracks, whose length comes when it is done. */
static UINT32 put_sound(made *to, UINT32 category, UINT32 volume, int pitch, UINT32 priority, UINT32 tracks, UINT32 wave)
{
	const UINT32 begin = to->size;
	put(to, tracks != 0, 1);
	put(to, category, 2);
	put(to, volume, 1);
	put(to, pitch, 2);
	put(to, priority, 1);
	put(to, 12, 2);
	if (tracks)
		put(to, tracks, 1);
	else {
		put(to, wave, 2);
		put(to, 0, 1);
	}
	return begin;
}
static UINT32 put_track(made *to, UINT32 volume)
{
	put(to, volume, 1);
	put(to, 0, 4);
	put(to, 0x5dc0, 2);
	put(to, 1000, 2);
	return to->size - 8;
}
static void begin_track(made *to, UINT32 track, UINT32 events)
{
	set(to, track, to->size);
	put(to, events, 1);
}
static void end_sound(made *to, UINT32 begin)
{
	to->data[begin + 7] = (BYTE)(to->size - begin);
	to->data[begin + 8] = (BYTE)((to->size - begin) >> 8);
}

enum { SOUND_PLAIN, SOUND_TRACKS, SOUND_LOOP, SOUND_STOPS, SOUND_MARKS, SOUND_TURNS, SOUNDS };
enum { CUE_PLAIN, CUE_TRACKS, CUE_ORDERED, CUE_LOOP, CUE_FAILS, CUE_REPLACES, CUE_BY_VALUE, CUE_MARKS, CUE_STOPS, CUES };
static const char *const cue_names[CUES] = {"c1", "c2", "c3", "c4", "c5", "c6", "c7", "c8", "c9"};

static void put_whole_cue(made *to, UINT32 flags, UINT32 code, UINT32 limit, UINT32 fade_in, UINT32 fade_out, UINT32 behaviour)
{
	put(to, flags, 1);
	put(to, code, 4);
	put(to, NOWHERE, 4);
	put(to, limit, 1);
	put(to, fade_in, 2);
	put(to, fade_out, 2);
	put(to, behaviour << 3, 1);
}

static void make_sounds(made *to, UINT32 version)
{
	static const BYTE turns[] = {WAVE_MONO, WAVE_BYTES, WAVE_PACKED};
	UINT32 sounds[SOUNDS], tracks[2], tables[CUES];
	BYTE places[CUES];
	to->size = 0;
	put(to, 0x4b424453, 4);
	put(to, version, 2);
	put(to, 43, 2);
	put(to, 0, 2);
	put(to, 0x0bb752a2, 4);
	put(to, 0x01dc0b0c, 4);
	put(to, 1, 1);
	put(to, 1, 2);
	put(to, CUES - 1, 2);
	put(to, 0, 2);
	put(to, PLACES, 2);
	put(to, 1, 1);
	put(to, SOUNDS, 2);
	put(to, CUES * 3, 2);
	put(to, 0, 2);
	const UINT32 offsets = to->size;
	for (int at = 0; at < 10; ++at)
		put(to, NOWHERE, 4);
	put_text(to, "sb", 64);
	set(to, offsets + 24, to->size);
	put_text(to, "wb", 64);
	set(to, offsets + 36, to->size);
	sounds[SOUND_PLAIN] = put_sound(to, 1, 180, 0, 0, 0, WAVE_MONO);
	sounds[SOUND_TRACKS] = put_sound(to, 1, 0x58, 66, 3, 2, 0);
	tracks[0] = put_track(to, 0xa8);
	tracks[1] = put_track(to, 200);
	begin_track(to, tracks[0], 2);
	put_wave_event(to, 0, WAVE_MONO, 0);
	put_wave_event(to, 150, WAVE_BYTES, 0);
	begin_track(to, tracks[1], 1);
	put_wave_event(to, 0, WAVE_STEREO, 1);
	end_sound(to, sounds[SOUND_TRACKS]);
	sounds[SOUND_LOOP] = put_sound(to, 2, 0xe9, -8, 7, 1, 0);
	tracks[0] = put_track(to, 180);
	begin_track(to, tracks[0], 1);
	put_wave_event(to, 0, WAVE_MONO, 0xff);
	end_sound(to, sounds[SOUND_LOOP]);
	sounds[SOUND_STOPS] = put_sound(to, 2, 180, 0, 0, 1, 0);
	tracks[0] = put_track(to, 180);
	begin_track(to, tracks[0], 2);
	put_wave_event(to, 0, WAVE_MONO, 0xff);
	put_event(to, 0, 100);
	put(to, 3, 1);
	end_sound(to, sounds[SOUND_STOPS]);
	sounds[SOUND_MARKS] = put_sound(to, 1, 180, 0, 0, 1, 0);
	tracks[0] = put_track(to, 180);
	begin_track(to, tracks[0], 3);
	put_wave_event(to, 0, WAVE_BYTES, 0);
	put_event(to, 9, 50);
	put(to, 77, 4);
	put_event(to, 9, 100);
	put(to, 78, 4);
	end_sound(to, sounds[SOUND_MARKS]);
	sounds[SOUND_TURNS] = put_sound(to, 1, 180, 0, 0, 1, 0);
	tracks[0] = put_track(to, 180);
	begin_track(to, tracks[0], 1);
	put_waves_event(to, 0, 1, turns, ARRAYSIZE(turns));
	end_sound(to, sounds[SOUND_TURNS]);
	set(to, offsets, to->size);
	put(to, 4, 1);
	put(to, sounds[SOUND_PLAIN], 4);
	const UINT32 whole = to->size;
	set(to, offsets + 4, whole);
	for (int cue = 1; cue < CUES; ++cue)
		switch (cue) {
		case CUE_TRACKS: put_whole_cue(to, 5, sounds[SOUND_TRACKS], 0xff, 0, 0, 0); break;
		case CUE_LOOP: put_whole_cue(to, 5, sounds[SOUND_LOOP], 0xff, 0, 50, 0); break;
		case CUE_FAILS: put_whole_cue(to, 5, sounds[SOUND_LOOP], 1, 0, 0, 0); break;
		case CUE_REPLACES: put_whole_cue(to, 5, sounds[SOUND_LOOP], 1, 0, 0, 2); break;
		case CUE_MARKS: put_whole_cue(to, 5, sounds[SOUND_MARKS], 0xff, 0, 0, 0); break;
		case CUE_STOPS: put_whole_cue(to, 5, sounds[SOUND_STOPS], 0xff, 0, 0, 0); break;
		case CUE_BY_VALUE: put_whole_cue(to, 3, 0, 0xff, 0, 0, 0); break;
		default: put_whole_cue(to, 1, 0, 0xff, 0, 0, 0);
		}
	set(to, offsets + 16, to->size);
	tables[CUE_ORDERED] = to->size;
	put(to, 3 | 1 << 19, 4);
	put(to, 0xffff, 2);
	put(to, 0xffff, 2);
	for (int at = 0; at < 3; ++at) {
		static const BYTE which[] = {SOUND_PLAIN, SOUND_TURNS, SOUND_TRACKS}, high[] = {20, 60, 100};
		put(to, sounds[which[at]], 4);
		put(to, at ? high[at - 1] : 0, 1);
		put(to, high[at], 1);
	}
	tables[CUE_BY_VALUE] = to->size;
	put(to, 2 | 3 << 16 | 3 << 19, 4);
	put(to, 0xffff, 2);
	/* The variable of the cue, v2. */
	put(to, 8, 2);
	for (int at = 0; at < 2; ++at) {
		put(to, sounds[at ? SOUND_MARKS : SOUND_LOOP], 4);
		put_float(to, at ? 20 : 0);
		put_float(to, at ? 100 : 20);
		put(to, 1, 4);
	}
	set(to, offsets + 20, to->size);
	/* How one sound of that cue gives way to another: from none and from each of the two. */
	set(to, whole + (CUE_BY_VALUE - 1) * 15 + 5, to->size);
	put(to, 6, 4);
	for (int at = 0; at < 6; ++at) {
		put(to, NOWHERE, 4);
		for (int rest = 0; rest < 11; ++rest)
			put(to, 0, 2);
	}
	set(to, whole + (CUE_ORDERED - 1) * 15 + 1, tables[CUE_ORDERED]);
	set(to, whole + (CUE_BY_VALUE - 1) * 15 + 1, tables[CUE_BY_VALUE]);
	for (int cue = 0; cue < CUES; ++cue)
		places[cue] = (BYTE)((cue_names[cue][0] + cue_names[cue][1] + NAME_STEP) % PLACES);
	put_names(to, offsets + 28, offsets + 32, offsets + 8, cue_names, places, CUES);
	seal(to);
}
