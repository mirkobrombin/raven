/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The effects of DirectSound over sounds of one or two channels. Their formulas were fitted to what the effects of Windows answer to
 * impulses, ramps and steady sounds; the room of I3DL2 follows the parameters its specification gives. */
#include "effects.h"
#include <math.h>
#include <string.h>

#define PI 3.14159265358979323846

static float size_of(double sound) { return (float)(sound < 0 ? -sound : sound); }
static double from_decibel(double decibel) { return pow(10, decibel / 20); }

/* ---- lines ---- */

static float line_read(const sound_line *line, DWORD back) { return line->sounds[(line->at + line->size - back) % line->size]; }

/* Sounds too weak to be heard are dropped, before they become numbers that processors are slow with. */
static void line_write(sound_line *line, float sound)
{
	line->sounds[line->at] = sound < 1e-15f && sound > -1e-15f ? 0 : sound;
	line->at = (line->at + 1) % line->size;
}

/* ---- filters ---- */

static double filter_run(filter *self, DWORD channel, double sound)
{
	double *const in = self->in[channel], *const out = self->out[channel];
	double made = self->b0 * sound + self->b1 * in[0] + self->b2 * in[1] - self->a1 * out[0] - self->a2 * out[1];
	if (made < 1e-15 && made > -1e-15)
		made = 0;
	in[1] = in[0];
	in[0] = sound;
	out[1] = out[0];
	out[0] = made;
	return made;
}

/* No effect reaches above a third of the rate. */
static double angle_of(double hertz, DWORD rate) { return 2 * PI * (hertz > rate / 3. ? rate / 3. : hertz) / rate; }

/* A bell over `semitones` around a frequency. */
static void filter_peak(filter *self, double angle, double semitones, double decibel)
{
	const double raise = pow(10, decibel / 40), half = log(2) / 2 * semitones / 12 * angle / sin(angle);
	const double width = sin(angle) * (exp(half) - exp(-half)) / 2, whole = 1 + width / raise;
	self->b0 = (1 + width * raise) / whole;
	self->b1 = self->a1 = -2 * cos(angle) / whole;
	self->b2 = (1 - width * raise) / whole;
	self->a2 = (1 - width / raise) / whole;
}

/* The two poles that round the edges of a distorted sound. */
static void filter_resonance(filter *self, double angle, double band)
{
	const double tangent = tan(band / 2);
	self->a2 = (1 - tangent) / (1 + tangent);
	self->a1 = -cos(angle) * (1 + self->a2);
	self->b0 = sqrt(1 - self->a2 * self->a2) * sin(angle);
	self->b1 = self->b2 = 0;
}

/* ---- gargle ---- */

static void gargle_run(effect *self, float *sounds, DWORD frames)
{
	const DWORD period = (DWORD)(self->rate / self->values[0]);
	const float half = period / 2.f;
	for (DWORD frame = 0; frame < frames; ++frame, sounds += self->channels) {
		if (self->place > period)
			self->place = 0;
		const DWORD place = self->place++;
		float gain;
		if (self->values[1])
			gain = place < period / 2 + 1 ? half / (period / 2 + 1) : 0;
		else
			gain = half ? (place < period - place ? place : period - place) / half : 1;
		for (DWORD channel = 0; channel < self->channels; ++channel)
			sounds[channel] *= gain;
	}
}

/* ---- chorus and flanger ---- */

/* The wave that moves the delay, from -1 to 1, `turn` turns into it. */
static double wave_at(BOOL sine, double turn)
{
	turn -= floor(turn);
	if (sine)
		return sin(2 * PI * turn);
	return turn < .5 ? 4 * turn - 1 : 3 - 4 * turn;
}
