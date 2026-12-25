/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * msgsm32.acm, GSM 6.10: speech as the filter a mouth is and the pulses that go through it, in the whole numbers that ETSI's recommendation 06.10 counts
 * with, so that every bit is what any other phone makes of it. A block holds two frames of 160 samples in 65 bytes, the lowest bits first. */
#include "codec.h"

enum { FRAME = 160, PART = 40, PARTS = 4, PULSES = 13, ORDER = 8, HISTORY = 120, BLOCK_BYTES = 65, FRAME_BITS = 260 };

typedef struct { int lag, gain, grid, loudest, pulses[PULSES]; } part;
typedef struct { int areas[ORDER]; part parts[PARTS]; } frame;

/* The two directions each go on from the frame before. */
typedef struct {
	int history[HISTORY], areas[ORDER], filter[ORDER + 1];
	int lag, last;
	/* What takes the constant part out of a sound and lifts its high tones. */
	int offset_last, offset, lifted;
} state;

static const int area_least[ORDER] = {-32, -32, -16, -16, -8, -8, -4, -4}, area_most[ORDER] = {31, 31, 15, 15, 7, 7, 3, 3}, area_bits[ORDER] = {6, 6, 5, 5, 4, 4, 3, 3};
static const int area_scale[ORDER] = {20480, 20480, 20480, 20480, 13964, 15360, 8534, 9036}, area_shift[ORDER] = {0, 0, 2048, -2560, 94, -1792, -341, -1144};
static const int area_back[ORDER] = {13107, 13107, 13107, 13107, 19223, 17476, 31454, 29708};
static const int gain_steps[4] = {6554, 16384, 26214, 32767}, gains[4] = {3277, 11469, 21299, 32767};
static const int pulse_scale[8] = {29128, 26215, 23832, 21846, 20165, 18725, 17476, 16384}, pulse_back[8] = {18431, 20479, 22527, 24575, 26623, 28671, 30719, 32767};
static const int weights[11] = {-134, -374, 0, 2054, 5741, 8192, 5741, 2054, 0, -374, -134};

static inline int times(int a, int b) { return a == -32768 && b == -32768 ? 32767 : (a * b + 16384) >> 15; }
static inline int size_of(int value) { return value == -32768 ? 32767 : value < 0 ? -value : value; }

/* How far a number can go to the left before it changes its sign. */
static int room_above(int value)
{
	if (value < 0) {
		if (value <= -1073741824)
			return 0;
		value = ~value;
	}
	return value ? __builtin_clz((unsigned)value) - 1 : 31;
}

static int divided(int number, int by)
{
	int result = 0;
	for (int bit = 0; number && bit < 15; ++bit) {
		result <<= 1;
		number <<= 1;
		if (number >= by)
			number -= by, ++result;
	}
	return result;
}

/* ---- what both directions do ---- */

static void areas_back(const int *codes, int *out)
{
	for (int index = 0; index < ORDER; ++index) {
		int value = (codes[index] + area_least[index]) * 1024;
		value = times(area_back[index], limited(value - area_shift[index] * 2));
		out[index] = limited(value * 2);
	}
}

/* The reflections for the samples from `start`, which come over from those of the frame before in three steps. */
static void reflections(const int *before, const int *now, int start, int *out)
{
	for (int index = 0; index < ORDER; ++index) {
		const int old = before[index], new = now[index];
		const int value = start == 0 ? (old >> 2) + (new >> 2) + (old >> 1) : start == 13 ? (old >> 1) + (new >> 1) : start == 27 ? (old >> 2) + (new >> 2) + (new >> 1) : new;
		const int size = size_of(value), made = size < 11059 ? size << 1 : size < 20070 ? size + 11059 : limited((size >> 2) + 26112);
		out[index] = value < 0 ? -made : made;
	}
}

static const int spans[5] = {0, 13, 27, 40, FRAME};

static void split_loudest(int code, int *power, int *part_of)
{
	int up = code > 15 ? (code >> 3) - 1 : 0, rest = code - up * 8;
	if (!rest)
		up = -4, rest = 7;
	else {
		for (; rest <= 7; --up)
			rest = rest << 1 | 1;
		rest -= 8;
	}
	*power = up, *part_of = rest;
}

static void pulses_back(const part *is, int *out)
{
	int power, rest;
	split_loudest(is->loudest, &power, &rest);
	const int down = 6 - power, half = down > 0 ? 1 << (down - 1) : 0;
	memset(out, 0, PART * sizeof *out);
	for (int index = 0; index < PULSES; ++index)
		out[is->grid + 3 * index] = limited(times(pulse_back[rest], (is->pulses[index] * 2 - 7) * 4096) + half) >> down;
}

static void remember(state *self, const int *samples)
{
	memmove(self->history, self->history + PART, (HISTORY - PART) * sizeof *self->history);
	memcpy(self->history + HISTORY - PART, samples, PART * sizeof *samples);
}

/* ---- bits ---- */

static int take(const BYTE *in, int *at, int count)
{
	int value = 0;
	for (int bit = 0; bit < count; ++bit, ++*at)
		value |= (in[*at >> 3] >> (*at & 7) & 1) << bit;
	return value;
}

static void put(BYTE *out, int *at, int value, int count)
{
	for (int bit = 0; bit < count; ++bit, ++*at)
		out[*at >> 3] |= (BYTE)((value >> bit & 1) << (*at & 7));
}

static void read_frame(const BYTE *in, int at, frame *out)
{
	for (int index = 0; index < ORDER; ++index)
		out->areas[index] = take(in, &at, area_bits[index]);
	for (part *is = out->parts; is < out->parts + PARTS; ++is) {
		is->lag = take(in, &at, 7), is->gain = take(in, &at, 2), is->grid = take(in, &at, 2), is->loudest = take(in, &at, 6);
		for (int index = 0; index < PULSES; ++index)
			is->pulses[index] = take(in, &at, 3);
	}
}

static void write_frame(BYTE *out, int at, const frame *in)
{
	for (int index = 0; index < ORDER; ++index)
		put(out, &at, in->areas[index], area_bits[index]);
	for (const part *is = in->parts; is < in->parts + PARTS; ++is) {
		put(out, &at, is->lag, 7), put(out, &at, is->gain, 2), put(out, &at, is->grid, 2), put(out, &at, is->loudest, 6);
		for (int index = 0; index < PULSES; ++index)
			put(out, &at, is->pulses[index], 3);
	}
}

/* ---- to sound ---- */

static void to_sound(state *self, const frame *in, SHORT *out)
{
	int driven[FRAME], pulses[PART], areas[ORDER], bends[ORDER];
	for (int index = 0; index < PARTS; ++index) {
		const part *const is = &in->parts[index];
		int *const made = driven + index * PART;
		pulses_back(is, pulses);
		if (is->lag >= PART && is->lag <= HISTORY)
			self->lag = is->lag;
		for (int at = 0; at < PART; ++at)
			made[at] = limited(pulses[at] + times(gains[is->gain], self->history[HISTORY - self->lag + at]));
		remember(self, made);
	}
	areas_back(in->areas, areas);
	for (int span = 0; span < 4; ++span) {
		reflections(self->areas, areas, spans[span], bends);
		for (int at = spans[span]; at < spans[span + 1]; ++at) {
			int sample = driven[at];
			for (int index = ORDER - 1; index >= 0; --index) {
				sample = limited(sample - times(bends[index], self->filter[index]));
				self->filter[index + 1] = limited(self->filter[index] + times(bends[index], sample));
			}
			self->filter[0] = sample;
			self->last = limited(sample + times(self->last, 28180));
			out[at] = (SHORT)(limited(self->last * 2) & ~7);
		}
	}
	memcpy(self->areas, areas, sizeof areas);
}

/* ---- from sound ---- */

static int limited_long(LONGLONG value) { return value > 2147483647 ? 2147483647 : value < -2147483647 - 1 ? -2147483647 - 1 : (int)value; }

static void prepare(state *self, const SHORT *in, int *out)
{
	for (int at = 0; at < FRAME; ++at) {
		const int sample = (in[at] >> 3) * 4, change = sample - self->offset_last;
		const int high = self->offset >> 15, low = self->offset - high * 32768;
		self->offset_last = sample;
		self->offset = limited_long((LONGLONG)high * 32735 + change * 32768 + times(low, 32735));
		const int lifted = times(self->lifted, -28180);
		self->lifted = limited_long((LONGLONG)self->offset + 16384) >> 15;
		out[at] = limited(self->lifted + lifted);
	}
}

static int loudest_of(const int *samples, int count, int apart)
{
	int most = 0;
	for (int at = 0; at < count; ++at)
		most = max(most, size_of(samples[at * apart]));
	return most;
}

/* How much the sound is like itself a few samples ago; a loud one loses its lowest bits here for good, as the recommendation has it. */
static void likeness(int *samples, int *out)
{
	const int most = loudest_of(samples, FRAME, 1), down = most ? 4 - room_above(most << 16) : 0;
	if (down > 0)
		for (int at = 0; at < FRAME; ++at)
			samples[at] = times(samples[at], 16384 >> (down - 1));
	for (int apart = 0; apart <= ORDER; ++apart) {
		int sum = 0;
		for (int at = apart; at < FRAME; ++at)
			sum += samples[at] * samples[at - apart];
		out[apart] = sum * 2;
	}
	if (down > 0)
		for (int at = 0; at < FRAME; ++at)
			samples[at] = limited(samples[at] * (1 << down));
}

static void find_reflections(const int *like, int *out)
{
	int ahead[ORDER + 1], behind[ORDER + 1];
	memset(out, 0, ORDER * sizeof *out);
	if (!like[0])
		return;
	const int up = room_above(like[0]);
	for (int index = 0; index <= ORDER; ++index)
		ahead[index] = behind[index] = (int)((unsigned)like[index] << up) >> 16;
	for (int index = 0; index < ORDER; ++index) {
		const int size = size_of(ahead[1]);
		if (ahead[0] < size)
			return;
		const int bend = ahead[1] > 0 ? -divided(size, ahead[0]) : divided(size, ahead[0]);
		out[index] = bend;
		ahead[0] = limited(ahead[0] + times(ahead[1], bend));
		for (int at = 1; at < ORDER - index; ++at) {
			const int next = ahead[at + 1], back = behind[at];
			ahead[at] = limited(next + times(back, bend));
			behind[at] = limited(back + times(next, bend));
		}
	}
}

static void code_areas(const int *bends, int *out)
{
	for (int index = 0; index < ORDER; ++index) {
		const int size = size_of(bends[index]), area = size < 22118 ? size >> 1 : size < 31130 ? size - 11059 : (size - 26112) * 4;
		const int value = limited(limited(times(area_scale[index], bends[index] < 0 ? -area : area) + area_shift[index]) + 256) >> 9;
		out[index] = max(min(value, area_most[index]), area_least[index]) - area_least[index];
	}
}

/* Takes what the filter says out of the sound. */
static void flatten(state *self, const int *areas, int *samples)
{
	int bends[ORDER];
	for (int span = 0; span < 4; ++span) {
		reflections(self->areas, areas, spans[span], bends);
		for (int at = spans[span]; at < spans[span + 1]; ++at) {
			int rest = samples[at], kept = rest;
			for (int index = 0; index < ORDER; ++index) {
				const int before = self->filter[index];
				self->filter[index] = kept;
				kept = limited(before + times(bends[index], rest));
				rest = limited(rest + times(bends[index], before));
			}
			samples[at] = rest;
		}
	}
}
