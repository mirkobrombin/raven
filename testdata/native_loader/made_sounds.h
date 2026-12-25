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
