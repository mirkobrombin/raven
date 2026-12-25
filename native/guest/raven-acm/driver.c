/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The driver around a codec: what it says of itself and of its formats, and streams that go block by block. */
#include "codec.h"

/* A program opens a driver as often as it likes; nothing is kept for one. */
#define INSTANCE 1

typedef struct {
	conversion with;
	BOOL packs;
	SHORT *samples;
} stream;

static const WORD plain_bits[] = {8, 16};

static void describe_plain(WAVEFORMATEX *out, WORD channels, DWORD rate, WORD bits)
{
	out->wFormatTag = WAVE_FORMAT_PCM, out->nChannels = channels, out->nSamplesPerSec = rate, out->wBitsPerSample = bits;
	out->nBlockAlign = (WORD)(channels * bits / 8), out->nAvgBytesPerSec = rate * out->nBlockAlign;
}

static BOOL right_plain(const WAVEFORMATEX *format)
{
	return format->wFormatTag == WAVE_FORMAT_PCM && format->nChannels >= 1 && format->nChannels <= this_codec.most_channels && format->nSamplesPerSec &&
		(format->wBitsPerSample == 16 || (format->wBitsPerSample == 8 && this_codec.eight_bits)) && format->nBlockAlign == format->nChannels * format->wBitsPerSample / 8;
}

static const codec_tag *tag_of(DWORD tag)
{
	for (int index = 0; index < this_codec.tag_count; ++index)
		if (this_codec.tags[index].tag == tag)
			return &this_codec.tags[index];
	return NULL;
}

static BOOL right(const WAVEFORMATEX *format)
{
	return format->wFormatTag == WAVE_FORMAT_PCM ? right_plain(format) : tag_of(format->wFormatTag) && format->nChannels >= 1 && format->nChannels <= this_codec.most_channels &&
		format->nSamplesPerSec && this_codec.right(format);
}

static void copy(WCHAR *out, int count, const WCHAR *text) { lstrcpynW(out, text ? text : L"", count); }

/* ---- what it says of itself ---- */

static LRESULT driver_details(ACMDRIVERDETAILSW *out)
{
	ACMDRIVERDETAILSW about;
	memset(&about, 0, sizeof about);
	about.cbStruct = min(out->cbStruct, sizeof about);
	about.fccType = ACMDRIVERDETAILS_FCCTYPE_AUDIOCODEC, about.wMid = this_codec.maker ? this_codec.maker : 1, about.wPid = this_codec.product;
	about.vdwACM = 0x03320000, about.vdwDriver = this_codec.version ? this_codec.version : 0x04000000, about.fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CODEC, about.cFormatTags = this_codec.tag_count + 1;
	copy(about.szShortName, ARRAYSIZE(about.szShortName), this_codec.name);
	copy(about.szLongName, ARRAYSIZE(about.szLongName), this_codec.description);
	copy(about.szCopyright, ARRAYSIZE(about.szCopyright), this_codec.copyright);
	copy(about.szFeatures, ARRAYSIZE(about.szFeatures), this_codec.features);
	memcpy(out, &about, about.cbStruct);
	return MMSYSERR_NOERROR;
}

static DWORD packed_count(void) { return this_codec.describe ? (DWORD)this_codec.rate_count * this_codec.most_channels : 0; }
static DWORD plain_count(void) { return this_codec.rate_count * this_codec.most_channels * (this_codec.eight_bits ? 2 : 1); }
