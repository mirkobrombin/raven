/* SPDX-License-Identifier: MIT */
#include "synth.h"

#include <string.h>

#define SINES 1024
#define VOICES 64

/* How an instrument sounds: how much faster the sine that bends runs, how far it bends and how long it goes on doing so (0 for as long
 * as the note), then the loudness over time in seconds, with the level a held note stays at. */
typedef struct patch {
	float ratio, depth, depth_time, attack, decay, sustain, release;
} patch;

/* One for each of General MIDI's families of eight. */
static const patch families[16] = {
	{1.0f, 1.8f, 0.4f, 0.002f, 1.5f, 0.0f, 0.15f}, /* piano */
	{3.5f, 1.2f, 0.5f, 0.001f, 1.2f, 0.0f, 0.4f}, /* chromatic percussion */
	{2.0f, 0.9f, 0.0f, 0.008f, 1.0f, 1.0f, 0.05f}, /* organ */
	{1.0f, 2.2f, 0.15f, 0.002f, 1.0f, 0.0f, 0.1f}, /* guitar */
	{1.0f, 2.0f, 0.2f, 0.003f, 1.2f, 0.2f, 0.08f}, /* bass */
	{1.0f, 1.2f, 0.0f, 0.08f, 0.5f, 0.8f, 0.2f}, /* strings */
	{1.0f, 1.0f, 0.0f, 0.1f, 0.5f, 0.85f, 0.3f}, /* ensemble */
	{1.0f, 2.2f, 0.0f, 0.03f, 0.3f, 0.8f, 0.1f}, /* brass */
	{2.0f, 1.5f, 0.0f, 0.02f, 0.2f, 0.85f, 0.08f}, /* reed */
	{2.0f, 0.3f, 0.0f, 0.04f, 0.2f, 0.9f, 0.1f}, /* pipe */
	{1.0f, 2.5f, 0.0f, 0.005f, 0.2f, 0.9f, 0.08f}, /* lead */
	{1.0f, 1.0f, 0.0f, 0.25f, 1.0f, 0.8f, 0.6f}, /* pad */
	{1.41f, 1.5f, 1.0f, 0.05f, 2.0f, 0.4f, 0.6f}, /* effects */
	{1.0f, 1.8f, 0.2f, 0.002f, 0.7f, 0.0f, 0.15f}, /* ethnic */
	{1.4f, 1.5f, 0.1f, 0.001f, 0.3f, 0.0f, 0.2f}, /* percussive */
	{7.3f, 3.0f, 0.0f, 0.05f, 1.0f, 0.3f, 0.3f}, /* sound effects */
};

/* A drum: its pitch in hertz and the pitch it starts from, how much of it is noise, and how long it rings. */
typedef struct drum {
	float pitch, from, noise, decay;
} drum;

typedef struct channel {
	BYTE program, volume, expression, pan, modulation;
	BOOL sustained;
	/* The pitch wheel in cents, and the semitones and cents it reaches. */
	int bend, range, tuning;
	BYTE parameter_high, parameter_low;
} channel;

typedef struct voice {
	BOOL active, released, held;
	BYTE channel, note;
	const patch *patch;
	float level, gain, depth, depth_fall, rise, fall, let_go;
	BOOL rising;
	DWORD carrier, modulator;
	float noise, slide;
	UINT age;
} voice;

struct synth {
	float rate;
	UINT age;
	DWORD random;
	float master;
	channel channels[16];
	voice voices[VOICES];
	/* What each drum note that is sounding needs beyond a patch. */
	patch drums[VOICES];
};

static float sines[SINES + 1];
/* 2 to the power of each cent of an octave. */
static float cents[1200];

void synth_init(void)
{
	/* Both are built by multiplying step by step: the turn by one entry, and one cent. */
	const double turn_cos = 0.99998117528260111, turn_sin = 0.0061358846491544753;
	double x = 1.0, y = 0.0, ratio = 1.0;
	for (int index = 0; index <= SINES; ++index) {
		sines[index] = (float)y;
		const double next = x * turn_cos - y * turn_sin;
		y = y * turn_cos + x * turn_sin;
		x = next;
	}
	for (int index = 0; index < 1200; ++index) {
		cents[index] = (float)ratio;
		ratio *= 1.0005777895065548;
	}
}
