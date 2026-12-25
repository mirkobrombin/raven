/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * msadp32.acm, Microsoft ADPCM: each sample is foretold from the two before it with one of the pairs of coefficients the format lists, and four bits say
 * how wrong that was. */
#include "codec.h"

enum { PAIRS = 7 };
static const ADPCMCOEFSET standard[PAIRS] = {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}};
static const SHORT adaptation[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};

static void describe(WAVEFORMATEX *out, WORD tag, WORD channels, DWORD rate)
{
	ADPCMWAVEFORMAT *const more = (ADPCMWAVEFORMAT *)out;
	const DWORD block = 256 * channels * max(rate / 11025, 1), frames = (block - 7 * channels) * 2 / channels + 2;
	out->wFormatTag = tag, out->nChannels = channels, out->nSamplesPerSec = rate, out->nBlockAlign = (WORD)block, out->wBitsPerSample = 4, out->cbSize = 4 + sizeof standard;
	out->nAvgBytesPerSec = (DWORD)(UInt32x32To64(rate, block) / frames);
	more->wSamplesPerBlock = (WORD)frames, more->wNumCoef = PAIRS;
	memcpy(more->aCoef, standard, sizeof standard);
}

static DWORD frames(const WAVEFORMATEX *format) { return ((const ADPCMWAVEFORMAT *)format)->wSamplesPerBlock; }

static BOOL right(const WAVEFORMATEX *format)
{
	const ADPCMWAVEFORMAT *const more = (const ADPCMWAVEFORMAT *)format;
	const int channels = format->nChannels, block = format->nBlockAlign - 7 * channels;
	return format->wBitsPerSample == 4 && format->cbSize >= 4 + sizeof standard && more->wNumCoef == PAIRS && !memcmp(more->aCoef, standard, sizeof standard) && block >= 0 &&
		frames(format) == (DWORD)(block * 2 / channels + 2);
}

typedef struct { int first, second, delta, before, last; } channel_state;

static int foretold(const channel_state *is) { return (is->last * is->first + is->before * is->second) >> 8; }

/* A block can ask for steps that grow past any number. */
#define LARGEST_STEP (0x7fffffff / 768)

static int step_on(channel_state *is, int code)
{
	const int sample = limited(foretold(is) + (code & 8 ? code - 16 : code) * is->delta);
	is->before = is->last;
	is->last = sample;
	is->delta = min(max(adaptation[code] * is->delta >> 8, 16), LARGEST_STEP);
	return sample;
}

/* The state a channel begins with for a pair of coefficients: the steps are a quarter of how wrong the first three samples are foretold. */
static channel_state begin(const SHORT *in, int channels, int pair, DWORD count)
{
	channel_state made = {standard[pair].iCoef1, standard[pair].iCoef2, 0, in[0], in[channels]};
	int wrong = 0;
	for (DWORD frame = 2; frame < 5 && frame < count; ++frame) {
		const int off = in[frame * channels] - ((in[(frame - 1) * channels] * made.first + in[(frame - 2) * channels] * made.second) >> 8);
		wrong += off < 0 ? -off : off;
	}
	made.delta = max(min(wrong / 12, 32767), 16);
	return made;
}

static int code_for(const channel_state *is, int sample) { return max(min((sample - foretold(is)) / is->delta, 7), -8) & 15; }

/* The pair that leaves the least of the block wrong, by the squares of what is. */
static int best_pair(const SHORT *in, int channels, DWORD count)
{
	ULONGLONG least = ~0ull;
	int best = 0;
	for (int pair = 0; pair < PAIRS; ++pair) {
		channel_state is = begin(in, channels, pair, count);
		ULONGLONG wrong = 0;
		for (DWORD frame = 2; frame < count && wrong < least; ++frame) {
			const LONGLONG off = in[frame * channels] - step_on(&is, code_for(&is, in[frame * channels]));
			wrong += (ULONGLONG)(off * off);
		}
		if (wrong < least)
			least = wrong, best = pair;
	}
	return best;
}
