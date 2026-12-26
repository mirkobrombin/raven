/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * imaadp32.acm, IMA ADPCM: the first sample of a block as it is, and four bits for how far each other one is from the one before it. */
#include "codec.h"

static const signed char index_change[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
static const SHORT steps[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
	337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
	9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

/* The size of the steps goes on from one block to the next. */
typedef struct { int index[2]; } state;

static void describe(WAVEFORMATEX *out, WORD tag, WORD channels, DWORD rate)
{
	const DWORD block = 256 * channels * max(rate / 11025, 1), frames = (block - 4 * channels) * 2 / channels + 1;
	out->wFormatTag = tag, out->nChannels = channels, out->nSamplesPerSec = rate, out->nBlockAlign = (WORD)block, out->wBitsPerSample = 4, out->cbSize = 2;
	out->nAvgBytesPerSec = (DWORD)(UInt32x32To64(rate, block) / frames);
	((IMAADPCMWAVEFORMAT *)out)->wSamplesPerBlock = (WORD)frames;
}

static DWORD frames(const WAVEFORMATEX *format) { return ((const IMAADPCMWAVEFORMAT *)format)->wSamplesPerBlock; }

static BOOL right(const WAVEFORMATEX *format)
{
	const int channels = format->nChannels, block = format->nBlockAlign - 4 * channels;
	return format->wBitsPerSample == 4 && format->cbSize >= 2 && block > 0 && !(block % (4 * channels)) && frames(format) == (DWORD)(block * 2 / channels + 1);
}

static void reset(conversion *self) { memset(self->state, 0, sizeof(state)); }

static int step_on(int sample, int *index, int code)
{
	const int step = steps[*index];
	int change = step >> 3;
	if (code & 4)
		change += step;
	if (code & 2)
		change += step >> 1;
	if (code & 1)
		change += step >> 2;
	*index = max(min(*index + index_change[code & 7], 88), 0);
	return limited(code & 8 ? sample - change : sample + change);
}

static int code_for(int change, int step)
{
	int code = change < 0 ? 8 : 0;
	change = change < 0 ? -change : change;
	if (change >= step)
		code |= 4, change -= step;
	if (change >= step >> 1)
		code |= 2, change -= step >> 1;
	return change >= step >> 2 ? code | 1 : code;
}

static DWORD pack(conversion *self, const SHORT *in, BYTE *out)
{
	const int channels = self->channels;
	int *const index = ((state *)self->state)->index;
	memset(out, 0, self->packed_bytes);
	for (int channel = 0; channel < channels; ++channel) {
		int sample = in[channel];
		put_word(out + channel * 4, sample);
		out[channel * 4 + 2] = (BYTE)index[channel];
		/* Four bytes of a channel at a time, the first of two samples in the lower half of one. */
		for (DWORD frame = 1; frame < self->frames; ++frame) {
			const DWORD at = frame - 1;
			const int code = code_for(in[frame * channels + channel] - sample, steps[index[channel]]);
			sample = step_on(sample, &index[channel], code);
			out[channels * 4 + at / 8 * 4 * channels + channel * 4 + at % 8 / 2] |= (BYTE)(at & 1 ? code << 4 : code);
		}
	}
	return self->packed_bytes;
}

static DWORD unpack(conversion *self, const BYTE *in, DWORD size, SHORT *out)
{
	const int channels = self->channels;
	if (size < (DWORD)(4 * channels))
		return 0;
	const DWORD count = min((size - 4 * channels) / (4 * channels) * 8 + 1, self->frames);
	for (int channel = 0; channel < channels; ++channel) {
		int sample = word_at(in + channel * 4), index = min(in[channel * 4 + 2], 88);
		out[channel] = (SHORT)sample;
		for (DWORD frame = 1; frame < count; ++frame) {
			const DWORD at = frame - 1;
			const int two = in[channels * 4 + at / 8 * 4 * channels + channel * 4 + at % 8 / 2];
			sample = step_on(sample, &index, at & 1 ? two >> 4 : two & 15);
			out[frame * channels + channel] = (SHORT)sample;
		}
	}
	return count;
}

static const codec_tag tags[] = {{WAVE_FORMAT_IMA_ADPCM, sizeof(IMAADPCMWAVEFORMAT), L"IMA ADPCM"}};
static const DWORD rates[] = {8000, 11025, 22050, 44100};
const codec this_codec = {.name = L"Microsoft IMA ADPCM", .description = L"Microsoft IMA ADPCM CODEC", .copyright = L"Copyright (C) 1992-1996 Microsoft Corporation",
	.features = L"Compresses and decompresses IMA ADPCM audio data.", .product = 34, .tags = tags, .tag_count = 1, .rates = rates, .rate_count = 4, .most_channels = 2,
	.eight_bits = TRUE, .describe = describe, .right = right, .frames = frames, .state_size = sizeof(state), .reset = reset, .pack = pack, .unpack = unpack};
