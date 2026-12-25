/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * msg711.acm, the two laws of G.711: each sample in eight bits, finer the quieter it is. */
#include "codec.h"

static void describe(WAVEFORMATEX *out, WORD tag, WORD channels, DWORD rate)
{
	out->wFormatTag = tag, out->nChannels = channels, out->nSamplesPerSec = rate, out->nBlockAlign = channels, out->nAvgBytesPerSec = rate * channels, out->wBitsPerSample = 8, out->cbSize = 0;
}

static BOOL right(const WAVEFORMATEX *format) { return format->wBitsPerSample == 8 && format->nBlockAlign == format->nChannels; }
static DWORD frames(const WAVEFORMATEX *format) { return (void)format, 1; }

static BYTE to_a(int sample)
{
	const int sign = sample < 0 ? 0x55 : 0xd5, size = (sample < 0 ? -sample : sample) >> 3;
	int part = 0;
	while (part < 7 && size >= 0x20 << part)
		++part;
	return (BYTE)((part << 4 | (min(size, 0xfff) >> (part < 2 ? 1 : part) & 15)) ^ sign);
}

static SHORT from_a(int code)
{
	code ^= 0x55;
	const int part = code >> 4 & 7, size = (code & 15) << 4;
	const int sample = part ? (size + 0x108) << (part - 1) : size + 8;
	return (SHORT)(code & 0x80 ? sample : -sample);
}

static BYTE to_u(int sample)
{
	const int sign = sample < 0 ? 0x80 : 0, size = min(sample < 0 ? -sample : sample, 32635);
	int part = 7;
	if (size < 124)
		return (BYTE)~(sign | size >> 3);
	while (!((size + 0x84) & 0x80 << part))
		--part;
	return (BYTE)~(sign | part << 4 | ((size + 0x84) >> (part + 3) & 15));
}

static SHORT from_u(int code)
{
	code = ~code;
	const int sample = ((((code & 15) << 3) + 0x84) << (code >> 4 & 7)) - 0x84;
	return (SHORT)(code & 0x80 ? -sample : sample);
}

static DWORD pack(conversion *self, const SHORT *in, BYTE *out)
{
	for (int channel = 0; channel < self->channels; ++channel)
		out[channel] = self->packed.wFormatTag == WAVE_FORMAT_ALAW ? to_a(in[channel]) : to_u(in[channel]);
	return self->packed_bytes;
}

static DWORD unpack(conversion *self, const BYTE *in, DWORD size, SHORT *out)
{
	if (size < self->channels)
		return 0;
	for (int channel = 0; channel < self->channels; ++channel)
		out[channel] = self->packed.wFormatTag == WAVE_FORMAT_ALAW ? from_a(in[channel]) : from_u(in[channel]);
	return 1;
}

static const codec_tag tags[] = {{WAVE_FORMAT_ALAW, sizeof(WAVEFORMATEX), L"CCITT A-Law"}, {WAVE_FORMAT_MULAW, sizeof(WAVEFORMATEX), L"CCITT u-Law"}};
static const DWORD rates[] = {8000, 11025, 16000, 22050, 44100};
const codec this_codec = {.name = L"Microsoft CCITT G.711", .description = L"Microsoft CCITT G.711 A-Law and u-Law CODEC",
	.copyright = L"Copyright (c) 1993-1996 Microsoft Corporation", .features = L"Compresses and decompresses CCITT G.711 A-Law and u-Law audio data.", .product = 37, .tags = tags,
	.tag_count = 2, .rates = rates, .rate_count = 5, .most_channels = 2, .eight_bits = FALSE, .describe = describe, .right = right, .frames = frames, .pack = pack,
	.unpack = unpack};
