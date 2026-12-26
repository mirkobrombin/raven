/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter that turns sound into another format with the codecs of the system. */
#include "convert.h"
#include <msacm.h>

typedef struct {
	converter base;
	IAMStreamConfig config;
	IPersistPropertyBag bag;
	IPersistStream saved;
	/* The kind of format to give, and the one format the program told; NULL while the codecs choose. */
	DWORD tag;
	WAVEFORMATEX *told;
	HACMSTREAM stream;
	/* The end of a sample that is no whole block. */
	BYTE *kept;
	DWORD left, room;
	/* The time of the next sample when it has none itself. */
	REFERENCE_TIME next;
} sounds;

/* The format of a type, with the last member that older ones lack; from LocalAlloc. */
static WAVEFORMATEX *wave_of(const AM_MEDIA_TYPE *type)
{
	WAVEFORMATEX *made;
	if (!same(&type->majortype, &MEDIATYPE_Audio) || !same(&type->formattype, &FORMAT_WaveFormatEx) || !type->pbFormat || type->cbFormat < sizeof(PCMWAVEFORMAT) ||
		!(made = LocalAlloc(LPTR, max(type->cbFormat, sizeof *made))))
		return NULL;
	memcpy(made, type->pbFormat, type->cbFormat);
	if (made->wFormatTag != WAVE_FORMAT_PCM && sizeof *made + made->cbSize <= max(type->cbFormat, sizeof *made))
		return made;
	if (made->wFormatTag != WAVE_FORMAT_PCM) {
		LocalFree(made);
		return NULL;
	}
	made->cbSize = 0;
	return made;
}

static BOOL converts(const WAVEFORMATEX *from, const WAVEFORMATEX *to)
{
	return !acmStreamOpen(NULL, NULL, (WAVEFORMATEX *)from, (WAVEFORMATEX *)to, NULL, 0, 0, ACM_STREAMOPENF_QUERY);
}

static BOOL suggested(const WAVEFORMATEX *from, WAVEFORMATEX *out)
{
	*out = (WAVEFORMATEX){.wFormatTag = WAVE_FORMAT_PCM};
	if (from->wFormatTag == WAVE_FORMAT_PCM)
		*out = *from;
	return !acmFormatSuggest(NULL, (WAVEFORMATEX *)from, out, sizeof *out, ACM_FORMATSUGGESTF_WFORMATTAG) && converts(from, out);
}

static HRESULT give_wave(const WAVEFORMATEX *wave, AM_MEDIA_TYPE *out)
{
	WAVEFORMATEX *const made = CoTaskMemAlloc(sizeof *made + wave->cbSize);
	if (!made)
		return E_OUTOFMEMORY;
	memcpy(made, wave, sizeof *made + wave->cbSize);
	*out = (AM_MEDIA_TYPE){.majortype = MEDIATYPE_Audio, .subtype = MEDIASUBTYPE_PCM, .bFixedSizeSamples = TRUE, .lSampleSize = wave->nBlockAlign,
		.formattype = FORMAT_WaveFormatEx, .cbFormat = sizeof *made + wave->cbSize, .pbFormat = (BYTE *)made};
	out->subtype.Data1 = wave->wFormatTag;
	return S_OK;
}

/* ---- types ---- */

enum { PLAIN_FORMATS = 24 };

static WAVEFORMATEX plain_format(ULONG index)
{
	static const DWORD rates[] = {44100, 22050, 11025, 8000, 48000, 32000};
	const WORD channels = index % 2 ? 1 : 2, bits = index / 2 % 2 ? 8 : 16, block = channels * bits / 8;
	const DWORD rate = rates[index / 4];
	return (WAVEFORMATEX){WAVE_FORMAT_PCM, channels, rate, rate * block, block, bits, 0};
}

/* Goes through the formats of codecs until the one that is asked for. */
typedef struct {
	const WAVEFORMATEX *from;
	WAVEFORMATEX *found;
	DWORD tag;
	ULONG left;
} search;

static WAVEFORMATEX *copy_wave(const WAVEFORMATEX *wave)
{
	const WORD more = wave->wFormatTag == WAVE_FORMAT_PCM ? 0 : wave->cbSize;
	WAVEFORMATEX *const made = LocalAlloc(LMEM_FIXED, sizeof *made + more);
	if (made) {
		memcpy(made, wave, sizeof *made + more);
		made->cbSize = more;
	}
	return made;
}
