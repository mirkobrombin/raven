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

static LRESULT tag_details(ACMFORMATTAGDETAILSW *out, DWORD how)
{
	DWORD index = 0;
	switch (how & ACM_FORMATTAGDETAILSF_QUERYMASK) {
	case ACM_FORMATTAGDETAILSF_INDEX:
		index = out->dwFormatTagIndex;
		break;
	case ACM_FORMATTAGDETAILSF_LARGESTSIZE:
		if (!out->dwFormatTag) {
			index = 1;
			break;
		}
		/* fall through */
	case ACM_FORMATTAGDETAILSF_FORMATTAG:
		if (out->dwFormatTag != WAVE_FORMAT_PCM) {
			const codec_tag *const tag = tag_of(out->dwFormatTag);
			if (!tag)
				return ACMERR_NOTPOSSIBLE;
			index = (DWORD)(tag - this_codec.tags) + 1;
		}
		break;
	default:
		return MMSYSERR_NOTSUPPORTED;
	}
	if (index > (DWORD)this_codec.tag_count)
		return ACMERR_NOTPOSSIBLE;
	const codec_tag *const tag = index ? &this_codec.tags[index - 1] : NULL;
	out->dwFormatTagIndex = index;
	out->dwFormatTag = tag ? tag->tag : WAVE_FORMAT_PCM;
	out->cbFormatSize = tag ? tag->size : sizeof(PCMWAVEFORMAT);
	out->fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CODEC;
	out->cStandardFormats = tag ? packed_count() : plain_count();
	/* The manager has the name of PCM. */
	copy(out->szFormatTag, ARRAYSIZE(out->szFormatTag), tag ? tag->name : NULL);
	return MMSYSERR_NOERROR;
}

static LRESULT format_details(ACMFORMATDETAILSW *out, DWORD how)
{
	switch (how & ACM_FORMATDETAILSF_QUERYMASK) {
	case ACM_FORMATDETAILSF_INDEX: {
		DWORD index = out->dwFormatIndex;
		if (out->dwFormatTag == WAVE_FORMAT_PCM) {
			if (index >= plain_count())
				return ACMERR_NOTPOSSIBLE;
			const DWORD depths = this_codec.eight_bits ? 2 : 1, kinds = this_codec.most_channels * depths;
			describe_plain(out->pwfx, (WORD)(index % this_codec.most_channels + 1), this_codec.rates[index / kinds], this_codec.eight_bits ? plain_bits[index % kinds / this_codec.most_channels] : 16);
		} else {
			if (!tag_of(out->dwFormatTag) || index >= packed_count())
				return ACMERR_NOTPOSSIBLE;
			this_codec.describe(out->pwfx, (WORD)out->dwFormatTag, (WORD)(index % this_codec.most_channels + 1), this_codec.rates[index / this_codec.most_channels]);
		}
		break;
	}
	case ACM_FORMATDETAILSF_FORMAT:
		if (!right(out->pwfx))
			return ACMERR_NOTPOSSIBLE;
		break;
	default:
		return MMSYSERR_NOTSUPPORTED;
	}
	out->fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CODEC;
	out->szFormat[0] = 0;
	if (this_codec.name_format && out->pwfx->wFormatTag != WAVE_FORMAT_PCM)
		this_codec.name_format(out->pwfx, out->szFormat);
	return MMSYSERR_NOERROR;
}
