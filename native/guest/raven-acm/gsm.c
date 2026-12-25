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
