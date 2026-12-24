/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the engine that turns the messages of channels into sound. An instrument that a program brought plays its waves; for
   any other patch the synthesizer of winmm.dll makes a sound of the General MIDI kind. */
#include "music.h"
#include "../raven-winmm/synth.h"

enum { VOICES = 96, GROUPS = 64, MESSAGES = 4096, PATCHES = 256, PIECE = 256 };

typedef struct {
	BYTE program, high, low, volume, expression, pan;
	BYTE parameter_high, parameter_low;
	BOOL sustained;
	/* The pitch wheel, and how many cents it reaches. */
	int bend, range, tuning;
	/* What the patch means here; NULL for the synthesizer. */
	instrument *instrument;
} channel;

typedef enum { attack, decay, sustain, release } stage;

typedef struct {
	/* NULL for a voice at rest. */
	sound *sound;
	DWORD channel, name, age;
	BYTE note, velocity;
	WORD group;
	BOOL held;
	double at;
	/* The frame a wave ends at, and the part that is repeated. */
	UINT end, loop_start, loop_length;
	float cents, gain, pan;
	shape shape;
	stage stage;
	float level;
} voice;

typedef struct {
	REFERENCE_TIME time;
	DWORD order;
	enum { short_message, long_message, wave_on, wave_off } type;
	DWORD group, message, channel;
	wave_start start;
	BYTE *data;
} event;

struct engine {
	CRITICAL_SECTION lock;
	UINT rate;
	DWORD order, age;
	channel channels[GROUPS][16];
	/* One synthesizer for each group that needs it. */
	synth *synths[GROUPS];
	voice voices[VOICES];
	/* Sorted by time, the first one last. */
	event events[MESSAGES];
	UINT waiting;
	struct { DWORD patch; instrument *instrument; } patches[PATCHES];
	UINT known;
	float gain, wanted, step;
	float mix[PIECE * 2];
	short made[PIECE * 2];
};

float power_of_two(float value)
{
	/* The whole part goes into the exponent; a polynomial has the rest. */
	const int whole = (int)value - (value < (float)(int)value);
	const float x = value - (float)whole;
	union { float value; DWORD bits; } scale;
	if (whole < -126)
		return 0;
	scale.bits = (DWORD)(min(whole, 127) + 127) << 23;
	return scale.value * (1 + x * (0.6931472f + x * (0.2402265f + x * (0.0555041f + x * (0.0096181f + x * 0.0013334f)))));
}

/* ---- life ---- */

static void reset_channel(channel *self)
{
	self->volume = 100;
	self->expression = 127;
	self->pan = 64;
	self->bend = 0;
	self->range = 200;
	self->tuning = 0;
	self->sustained = FALSE;
	self->parameter_high = self->parameter_low = 127;
}
