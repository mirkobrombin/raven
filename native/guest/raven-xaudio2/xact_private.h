/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* XACT: sounds made with its tool, which a program plays by the names of their cues. A cue plays one of its sounds, a sound the events of its tracks, and an event plays a
 * wave of a wave bank, one source voice of the XAudio2 engine beside it here. One lock guards an engine and all it made. A thread moves the cues on every few milliseconds:
 * the callbacks of the voices only leave marks for it, since they run under the lock of the audio engine, which the calls here take while they hold their own. */
#ifndef RAVEN_XACT_PRIVATE_H
#define RAVEN_XACT_PRIVATE_H

#include "xaudio2_private.h"
#include "xact_types.h"

typedef struct xact_engine xact_engine;
typedef struct xact_sound_bank xact_sound_bank;
typedef struct xact_wave_bank xact_wave_bank;
typedef struct xact_cue xact_cue;
typedef struct xact_wave xact_wave;

/* ---- reading the files ---- */

typedef struct reader {
	const BYTE *start, *at, *end;
	BOOL bad;
} reader;

/* Past the end a reader gives zeros and is bad from there on. */
static inline UINT32 take(reader *from, UINT32 bytes)
{
	UINT32 value = 0;
	if (from->bad || (SIZE_T)(from->end - from->at) < bytes) {
		from->bad = TRUE;
		return 0;
	}
	memcpy(&value, from->at, bytes);
	from->at += bytes;
	return value;
}
static inline float take_float(reader *from)
{
	const UINT32 bits = take(from, 4);
	float value;
	memcpy(&value, &bits, 4);
	return value;
}
static inline void skip(reader *from, UINT32 bytes)
{
	if ((SIZE_T)(from->end - from->at) < bytes)
		from->bad = TRUE;
	else
		from->at += bytes;
}
static inline void go_to(reader *from, UINT32 offset)
{
	if (offset > (SIZE_T)(from->end - from->start))
		from->bad = TRUE;
	else
		from->at = from->start + offset;
}

/* Memory that goes away with what it belongs to. */
typedef struct arena {
	struct arena *next;
} arena;
void *arena_take(arena **from, SIZE_T size);
void arena_free(arena **all);

/* ---- the settings of a project ---- */

typedef struct category {
	const char *name;
	BYTE limit, behaviour;
	WORD fade_in, fade_out, parent;
	/* What its maker set, and what the program sets. */
	float volume, wanted;
	UINT32 instances;
} category;

enum { VARIABLE_PUBLIC = 1, VARIABLE_READ_ONLY = 2, VARIABLE_OF_CUE = 4 };
typedef struct variable {
	const char *name;
	BYTE flags;
	float initial, low, high, value;
} variable;

/* A curve moves a parameter with a variable: volumes are hundredths of a decibel, pitches of a semitone. */
enum { CURVE_VOLUME, CURVE_PITCH, CURVE_REVERB, CURVE_FREQUENCY, CURVE_Q, CURVE_EFFECT };
typedef struct curve_point {
	float x, y;
	BYTE shape;
} curve_point;
typedef struct curve {
	UINT32 code;
	WORD variable, parameter;
	BYTE count;
	curve_point *points;
} curve;
