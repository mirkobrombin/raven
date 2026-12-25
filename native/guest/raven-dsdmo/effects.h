/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* effects.c: what each effect of DirectSound does to the sounds it is given. */
#pragma once
#include <windows.h>

enum effect_kind {
	EFFECT_GARGLE,
	EFFECT_CHORUS,
	EFFECT_FLANGER,
	EFFECT_ECHO,
	EFFECT_DISTORTION,
	EFFECT_COMPRESSOR,
	EFFECT_EQUALIZER,
	EFFECT_ROOM,
	EFFECT_WAVES,
	EFFECT_KINDS
};

enum { EFFECT_VALUES = 12, EFFECT_LINES = 9 };

/* Sounds kept for later, in a ring. */
typedef struct {
	float *sounds;
	DWORD size, at;
} sound_line;

/* One pole and two, with what they remember. */
typedef struct {
	double b0, b1, b2, a1, a2;
	double in[2][2], out[2][2];
} filter;

/* Two channels going round: each comes out of its line into an all-pass filter that turns one channel into the other, and back in. */
typedef struct {
	sound_line line[2], turn[2];
	DWORD delay[2], turn_delay;
	float gain[2], damp[2], turn_gain, last[2];
} tank;

typedef struct {
	enum effect_kind kind;
	/* The parameters, as the structure of the effect orders them. */
	float values[EFFECT_VALUES];
	DWORD rate, channels;
	BYTE *memory;
	sound_line lines[EFFECT_LINES];
	DWORD lengths[4], place;
	double turn, low[2], low_in, low_out, level;
	filter peak;
	tank tanks[2];
	float into, dry, wet, near_gain, far_gain, last[2];
} effect;

/* Makes the effect ready for a format, silent; the parameters are applied too. */
BOOL effect_start(effect *self, DWORD rate, DWORD channels);
void effect_stop(effect *self);
void effect_silence(effect *self);
/* Takes the parameters in `values`; what sounds goes on. */
void effect_apply(effect *self);
/* The sounds are one frame after the other, from -32768 to 32767. */
void effect_run(effect *self, float *sounds, DWORD frames);
