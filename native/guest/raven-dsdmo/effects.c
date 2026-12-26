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

/* Above the threshold the level, which follows the sound at the speeds of attack and release, takes back its part of the doublings. */
static void compressor_run(effect *self, float *sounds, DWORD frames)
{
	const float *const values = self->values;
	const double attack = 1 - pow(10, -1000. / (self->rate * values[1])), release = 1 - pow(10, -1000. / (self->rate * values[2]));
	const double threshold = 16 + values[3] / (20 * log10(2)), part = 1 - 1 / values[4];
	for (DWORD frame = 0; frame < frames; ++frame, sounds += self->channels) {
		float size = size_of(sounds[0]);
		if (self->channels == 2)
			size = (size + size_of(sounds[1])) / 2;
		const double level = size < 1 ? 0 : doubling_of(size);
		self->level += (level - self->level) * (level > self->level ? attack : release);
		double gain = self->wet;
		if (self->level > threshold) {
			const double less = -part * (self->level - threshold), whole = floor(less);
			gain *= (1 + less - whole) / (1u << (int)-whole);
		}
		for (DWORD channel = 0; channel < self->channels; ++channel) {
			line_write(&self->lines[channel], sounds[channel]);
			sounds[channel] = (float)(line_read(&self->lines[channel], 3) * gain);
		}
	}
}

/* ---- reverbs ---- */

#define TURNED .6180339887498949f

/* Each round loses what makes `seconds` fall by 60 dB, and its high sounds what makes them fall `high` times as fast. */
static double tank_apply(tank *self, DWORD rate, double seconds, double high)
{
	double power = 0;
	const double loss = -3 / (rate * seconds);
	self->turn_gain = (float)pow(10, loss * self->turn_delay);
	for (int side = 0; side < 2; ++side) {
		const DWORD round = self->delay[side] + self->turn_delay;
		const double kept = pow(10, loss * round);
		self->gain[side] = (float)pow(10, loss * self->delay[side]);
		self->damp[side] = (float)((1 - pow(10, loss * round * (1 / high - 1))) / 2);
		const double all = 1 + kept + kept * kept + kept * kept * kept + kept * kept * kept * kept;
		power += all * all;
	}
	return power;
}

static void tank_run(tank *self, float left, float right, float out[2])
{
	const float from_right = self->turn_gain * line_read(&self->turn[1], self->turn_delay);
	const float from_left = -self->turn_gain * line_read(&self->turn[0], self->turn_delay);
	const float in_right = line_read(&self->line[0], self->delay[0]) + TURNED * from_left;
	const float in_left = -line_read(&self->line[1], self->delay[1]) + TURNED * from_right;
	line_write(&self->turn[0], in_left);
	line_write(&self->turn[1], in_right);
	const float made[2] = {from_right - TURNED * in_left, from_left - TURNED * in_right}, given[2] = {left, right};
	for (int side = 0; side < 2; ++side) {
		line_write(&self->line[side], given[side] + self->gain[side] * (made[side] * (1 - self->damp[side]) + self->last[side] * self->damp[side]));
		self->last[side] = made[side];
		out[side] += made[side];
	}
}

/* The two tanks of a reverb, the second hearing the sides turned. */
static void tanks_run(effect *self, float left, float right, float out[2])
{
	out[0] = out[1] = 0;
	tank_run(&self->tanks[0], left, right, out);
	tank_run(&self->tanks[1], -right, left, out);
}

static float tanks_apply(effect *self, double seconds, double high)
{
	const double power = tank_apply(&self->tanks[0], self->rate, seconds, high) + tank_apply(&self->tanks[1], self->rate, seconds, high);
	return (float)(2 / sqrt(power / 4));
}

static void waves_run(effect *self, float *sounds, DWORD frames)
{
	for (DWORD frame = 0; frame < frames; ++frame, sounds += self->channels) {
		const float left = sounds[0] * self->into, right = sounds[self->channels - 1] * self->into;
		float made[2];
		tanks_run(self, left * self->wet, right * self->wet, made);
		if (self->channels == 2) {
			sounds[0] = left * self->dry + made[0];
			sounds[1] = right * self->dry + made[1];
		} else {
			sounds[0] = left * self->dry + (made[0] + made[1]) / 2;
		}
	}
}

/* A sound reaches the room's walls first, heard from four of them, and then goes round in it. */
static void room_run(effect *self, float *sounds, DWORD frames)
{
	static const float walls[4] = {1, .83f, .71f, .59f};
	for (DWORD frame = 0; frame < frames; ++frame, sounds += self->channels) {
		float near_by[2] = {0, 0}, made[2];
		for (DWORD side = 0; side < 2; ++side) {
			const float sound = sounds[side % self->channels];
			self->low[side] = self->low_in * sound + self->low_out * self->low[side];
			line_write(&self->lines[side], (float)(self->low[side] * self->into + sound * self->last[0]));
		}
		for (DWORD wall = 0; wall < 4; ++wall)
			near_by[wall & 1] += line_read(&self->lines[wall & 1], self->lengths[wall]) * walls[wall];
		const DWORD far_off = self->place;
		tanks_run(self, line_read(&self->lines[0], far_off) * self->far_gain, line_read(&self->lines[1], far_off) * self->far_gain, made);
		if (self->channels == 2)
			for (DWORD side = 0; side < 2; ++side)
				sounds[side] += near_by[side] * self->near_gain + made[side];
		else
			sounds[0] += (near_by[0] + near_by[1]) / 2 * self->near_gain + (made[0] + made[1]) / 2;
	}
}

static void room_apply(effect *self)
{
	const float *const values = self->values;
	static const float spread[4] = {0, .0043f, .0091f, .0137f};
	/* What the room keeps of high sounds is met at the frequency they are given at: a low-pass filter beside the whole sound. */
	const double high = from_decibel(values[1] / 100.), falling = exp(-angle_of(values[11], self->rate) / 2);
	const double room = from_decibel(values[0] / 100.);
	self->low_out = falling;
	self->low_in = 1 - falling;
	self->into = (float)(1 - high);
	self->last[0] = (float)high;
	self->near_gain = (float)(room * from_decibel(values[5] / 100.) / 2);
	for (int wall = 0; wall < 4; ++wall)
		self->lengths[wall] = 1 + (DWORD)((values[6] + spread[wall]) * self->rate);
	self->place = 1 + (DWORD)((values[6] + values[8]) * self->rate);
	self->far_gain = (float)(room * from_decibel(values[7] / 100.)) * tanks_apply(self, values[3], values[4]);
}

/* ---- all of them ---- */

/* The milliseconds of each line of the two tanks: a line and a turn together, and the turn. */
static const double rounds[2][2] = {{45.01, 63.67}, {53.54, 75.71}}, turns[2] = {12.54, 14.92};

static DWORD nearest(double milliseconds, DWORD rate) { return (DWORD)(milliseconds * rate / 1000 + .5); }

void effect_apply(effect *self)
{
	const float *const values = self->values;
	switch (self->kind) {
	case EFFECT_ECHO:
		for (int side = 0; side < 2; ++side) {
			self->lengths[side] = (DWORD)(values[2 + side] * self->rate / 1000);
			if (!self->lengths[side])
				self->lengths[side] = 1;
		}
		break;
	case EFFECT_DISTORTION:
		self->low_out = sqrt(1 - .4 * (1 - cos(angle_of(values[4], self->rate))));
		self->low_in = sqrt(1 - self->low_out * self->low_out);
		filter_resonance(&self->peak, angle_of(values[2], self->rate), angle_of(values[3], self->rate));
		self->wet = (float)from_decibel(values[0]);
		break;
	case EFFECT_COMPRESSOR:
		self->wet = (float)from_decibel(values[0]);
		break;
	case EFFECT_EQUALIZER:
		filter_peak(&self->peak, angle_of(values[0], self->rate), values[1], values[2]);
		break;
	case EFFECT_ROOM:
		room_apply(self);
		break;
	case EFFECT_WAVES:
		self->into = (float)from_decibel(values[0]);
		self->wet = (float)from_decibel(values[1]);
		self->dry = (float)sqrt(1 - self->wet * self->wet);
		self->wet *= tanks_apply(self, values[2] / 1000, values[3]);
		break;
	default:
		break;
	}
}

/* The room every line needs at its longest, in one block. */
BOOL effect_start(effect *self, DWORD rate, DWORD channels)
{
	sound_line *lines[EFFECT_LINES + 8];
	DWORD sizes[EFFECT_LINES + 8], count = 0;
	effect_stop(self);
	self->rate = rate;
	self->channels = channels;
#define LINE(which, frames) (lines[count] = (which), sizes[count++] = (DWORD)(frames) + 4)
	switch (self->kind) {
	case EFFECT_CHORUS:
	case EFFECT_FLANGER:
		LINE(&self->lines[0], 27. * rate / 1000 + 4);
		LINE(&self->lines[1], 2);
		LINE(&self->lines[2], 2);
		break;
	case EFFECT_ECHO:
		LINE(&self->lines[0], 2. * rate);
		LINE(&self->lines[1], 2. * rate);
		break;
	case EFFECT_COMPRESSOR:
		LINE(&self->lines[0], 2);
		LINE(&self->lines[1], 2);
		break;
	case EFFECT_ROOM:
		LINE(&self->lines[0], .42 * rate);
		LINE(&self->lines[1], .42 * rate);
		/* fall through */
	case EFFECT_WAVES:
		for (int each = 0; each < 2; ++each) {
			tank *const round = &self->tanks[each];
			round->turn_delay = nearest(turns[each], rate);
			for (int side = 0; side < 2; ++side) {
				round->delay[side] = nearest(rounds[each][side], rate) - round->turn_delay;
				LINE(&round->line[side], round->delay[side]);
				LINE(&round->turn[side], round->turn_delay);
			}
		}
		break;
	default:
		break;
	}
#undef LINE
	SIZE_T whole = 0;
	for (DWORD each = 0; each < count; ++each)
		whole += sizes[each] * sizeof(float);
	self->memory = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, whole + 1);
	if (!self->memory)
		return FALSE;
	float *next = (float *)self->memory;
	for (DWORD each = 0; each < count; ++each) {
		*lines[each] = (sound_line){next, sizes[each], 0};
		next += sizes[each];
	}
	effect_silence(self);
	effect_apply(self);
	return TRUE;
}

void effect_stop(effect *self)
{
	if (self->memory)
		HeapFree(GetProcessHeap(), 0, self->memory);
	self->memory = NULL;
}

static void line_silence(sound_line *line)
{
	if (line->sounds)
		memset(line->sounds, 0, line->size * sizeof(float));
}

void effect_silence(effect *self)
{
	if (!self->memory)
		return;
	const BOOL room = self->kind == EFFECT_ROOM;
	if (self->kind == EFFECT_ECHO || self->kind == EFFECT_COMPRESSOR || self->kind == EFFECT_CHORUS || self->kind == EFFECT_FLANGER || room)
		for (int each = 0; each < (self->kind == EFFECT_CHORUS || self->kind == EFFECT_FLANGER ? 3 : 2); ++each)
			line_silence(&self->lines[each]);
	if (self->kind == EFFECT_WAVES || room)
		for (int each = 0; each < 2; ++each)
			for (int side = 0; side < 2; ++side) {
				line_silence(&self->tanks[each].line[side]);
				line_silence(&self->tanks[each].turn[side]);
				self->tanks[each].last[side] = 0;
			}
	memset(self->peak.in, 0, sizeof self->peak.in);
	memset(self->peak.out, 0, sizeof self->peak.out);
	memset(self->low, 0, sizeof self->low);
	if (!room) {
		memset(self->last, 0, sizeof self->last);
		self->place = 0;
	}
	self->turn = self->level = 0;
}

void effect_run(effect *self, float *sounds, DWORD frames)
{
	switch (self->kind) {
	case EFFECT_GARGLE:
		gargle_run(self, sounds, frames);
		break;
	case EFFECT_CHORUS:
	case EFFECT_FLANGER:
		chorus_run(self, sounds, frames);
		break;
	case EFFECT_ECHO:
		echo_run(self, sounds, frames);
		break;
	case EFFECT_DISTORTION:
		distortion_run(self, sounds, frames);
		break;
	case EFFECT_COMPRESSOR:
		compressor_run(self, sounds, frames);
		break;
	case EFFECT_EQUALIZER:
		for (DWORD frame = 0; frame < frames; ++frame)
			for (DWORD channel = 0; channel < self->channels; ++channel, ++sounds)
				*sounds = (float)filter_run(&self->peak, channel, *sounds);
		break;
	case EFFECT_ROOM:
		room_run(self, sounds, frames);
		break;
	case EFFECT_WAVES:
		waves_run(self, sounds, frames);
		break;
	default:
		break;
	}
}
