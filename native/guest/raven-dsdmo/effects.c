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

/* Both are late by a time that a wave moves, a chorus around 16 ms and a flanger around the delay it is given, where its own sound is
 * late by two as well. What goes back does not move. One channel hears the mean of both sides. */
static void chorus_run(effect *self, float *sounds, DWORD frames)
{
	static const float phases[5][2] = {{0, .5f}, {0, -.25f}, {0, 0}, {0, .25f}, {.5f, 0}};
	const BOOL flanger = self->kind == EFFECT_FLANGER;
	const float *const values = self->values;
	const double thousandth = self->rate / 1000., middle = 2 + (flanger ? values[5] : 16) * thousandth;
	const double reach = values[1] / 100 * values[5] / 2 * thousandth;
	const float back = values[2] / 100, wet = values[0] / 100;
	const float *const phase = phases[(DWORD)values[6] % 5];
	sound_line *const line = self->lines;
	for (DWORD frame = 0; frame < frames; ++frame, sounds += self->channels) {
		const float in = self->channels == 2 ? (sounds[0] + sounds[1]) / 2 : sounds[0];
		line_write(line, in + back * line_read(line, (DWORD)middle));
		float made[2];
		for (DWORD side = 0; side < 2; ++side) {
			const double late = middle + reach * wave_at(values[4] != 0, self->turn + phase[side]);
			const DWORD whole = (DWORD)late;
			const float part = (float)(late - whole);
			/* The sound just written is one back already. */
			made[side] = line_read(line, whole + 1) * (1 - part) + line_read(line, whole + 2) * part;
		}
		if (self->channels == 1)
			made[0] = (made[0] + made[1]) / 2;
		for (DWORD channel = 0; channel < self->channels; ++channel) {
			float own = sounds[channel];
			if (flanger) {
				line_write(&self->lines[1 + channel], own);
				own = line_read(&self->lines[1 + channel], 3);
			}
			sounds[channel] = own * (1 - wet) + made[channel] * wet;
		}
		self->turn += values[3] / self->rate;
		self->turn -= floor(self->turn);
	}
}

/* ---- echo ---- */

/* A line for each side, that hears the mean of its last two sounds again. With the delays panned the sides feed each other. */
static void echo_run(effect *self, float *sounds, DWORD frames)
{
	const float wet = self->values[0] / 100, back = self->values[1] / 100, in = (float)sqrt(1 - back * back);
	const DWORD across = self->values[4] != 0;
	for (DWORD frame = 0; frame < frames; ++frame, sounds += self->channels) {
		float late[2], again[2];
		for (DWORD side = 0; side < 2; ++side) {
			late[side] = line_read(&self->lines[side], self->lengths[side]);
			again[side] = (late[side] + self->last[side]) / 2;
			self->last[side] = late[side];
		}
		for (DWORD side = 0; side < 2; ++side)
			line_write(&self->lines[side], sounds[side % self->channels] * in + back * again[side ^ across]);
		if (self->channels == 2)
			for (DWORD side = 0; side < 2; ++side)
				sounds[side] = sounds[side] * (1 - wet) + late[side ^ across] * wet;
		else
			sounds[0] = sounds[0] * (1 - wet) + (late[0] + late[1]) / 2 * wet;
	}
}

/* ---- distortion ---- */

/* How much each doubling of a sound adds, by the doublings below full scale that are heard alike, from 3 to 32. */
static const float doublings[] = {.75f, .5f, .4375f, .35f, .2925f, .25f, .235f, .22f, .1875f, .17f, .15625f, .14375f, .13375f, .125f, .12125f,
	.11375f, .1075f, .101875f, .096875f, .0925f, .088125f, .084375f, .080625f, .0775f, .074375f, .071875f, .069375f, .066875f, .064375f, .0625f};

/* Where a sound lies among the doublings, straight between them: nought at 1, one at 2. */
static float doubling_of(float sound)
{
	union { float number; DWORD bits; } parts = {sound};
	const int whole = (int)(parts.bits >> 23) - 127;
	parts.bits = (parts.bits & 0x7fffff) | 0x3f800000;
	return whole + (parts.number - 1);
}

static void distortion_run(effect *self, float *sounds, DWORD frames)
{
	const DWORD most = 3 + (DWORD)(self->values[1] * .29f);
	const float each = doublings[most - 3] * 32768, least = 65536.f / (1u << (most - 1));
	for (DWORD frame = 0; frame < frames; ++frame)
		for (DWORD channel = 0; channel < self->channels; ++channel, ++sounds) {
			self->low[channel] = self->low_in * *sounds + self->low_out * self->low[channel];
			float size = size_of(self->low[channel]);
			if (size < 1e-15f)
				self->low[channel] = size = 0;
			if (size > 65536)
				size = 65536;
			const float made = (size < least ? size / least : 1 + doubling_of(size / least)) * each;
			*sounds = (float)filter_run(&self->peak, channel, self->low[channel] < 0 ? -made : made) * self->wet;
		}
}

/* ---- compressor ---- */
