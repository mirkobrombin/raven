/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The converter between kinds of PCM, which the manager has within itself: one or two channels, eight or sixteen bits, and any rate, where each sample is
 * the nearest one of the source. */
#include "manager.h"

static const DWORD rates[] = {8000, 11025, 22050, 44100};
enum { FORMATS = ARRAYSIZE(rates) * 4 };

typedef struct { DWORD in_rate, out_rate, first; WORD in_channels, out_channels, in_bits, out_bits; } converter;

static BOOL right(const WAVEFORMATEX *format)
{
	return format->wFormatTag == WAVE_FORMAT_PCM && (format->nChannels == 1 || format->nChannels == 2) && (format->wBitsPerSample == 8 || format->wBitsPerSample == 16) && format->nSamplesPerSec &&
		format->nBlockAlign == format->nChannels * format->wBitsPerSample / 8 && format->nAvgBytesPerSec == format->nSamplesPerSec * format->nBlockAlign;
}

static void describe(WAVEFORMATEX *out, WORD channels, DWORD rate, WORD bits)
{
	out->wFormatTag = WAVE_FORMAT_PCM, out->nChannels = channels, out->nSamplesPerSec = rate, out->wBitsPerSample = bits;
	out->nBlockAlign = (WORD)(channels * bits / 8), out->nAvgBytesPerSec = rate * out->nBlockAlign;
}

static LRESULT driver_details(ACMDRIVERDETAILSW *out)
{
	ACMDRIVERDETAILSW about;
	memset(&about, 0, sizeof about);
	about.cbStruct = min(out->cbStruct, sizeof about);
	about.fccType = ACMDRIVERDETAILS_FCCTYPE_AUDIOCODEC, about.wMid = 1, about.wPid = 38, about.vdwACM = 0x03320000, about.vdwDriver = 0x05000000;
	about.fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CONVERTER, about.cFormatTags = 1;
	lstrcpynW(about.szShortName, L"MS-PCM", ARRAYSIZE(about.szShortName));
	lstrcpynW(about.szLongName, L"Microsoft PCM Converter", ARRAYSIZE(about.szLongName));
	lstrcpynW(about.szCopyright, L"Copyright (C) 1992-1996 Microsoft Corporation", ARRAYSIZE(about.szCopyright));
	lstrcpynW(about.szFeatures, L"Converts frequency and bits per sample of PCM audio data.", ARRAYSIZE(about.szFeatures));
	memcpy(out, &about, about.cbStruct);
	return MMSYSERR_NOERROR;
}

static LRESULT tag_details(ACMFORMATTAGDETAILSW *out, DWORD how)
{
	how &= ACM_FORMATTAGDETAILSF_QUERYMASK;
	if (how == ACM_FORMATTAGDETAILSF_INDEX ? out->dwFormatTagIndex != 0 : out->dwFormatTag != WAVE_FORMAT_PCM && (how != ACM_FORMATTAGDETAILSF_LARGESTSIZE || out->dwFormatTag))
		return ACMERR_NOTPOSSIBLE;
	out->dwFormatTagIndex = 0, out->dwFormatTag = WAVE_FORMAT_PCM, out->cbFormatSize = sizeof(PCMWAVEFORMAT);
	out->fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CONVERTER, out->cStandardFormats = FORMATS, out->szFormatTag[0] = 0;
	return MMSYSERR_NOERROR;
}

static LRESULT format_details(ACMFORMATDETAILSW *out, DWORD how)
{
	const DWORD index = out->dwFormatIndex;
	if ((how & ACM_FORMATDETAILSF_QUERYMASK) == ACM_FORMATDETAILSF_INDEX) {
		if (out->dwFormatTag != WAVE_FORMAT_PCM || index >= FORMATS)
			return ACMERR_NOTPOSSIBLE;
		describe(out->pwfx, index & 1 ? 2 : 1, rates[index / 4], index & 2 ? 16 : 8);
	} else if (!right(out->pwfx))
		return ACMERR_NOTPOSSIBLE;
	out->fdwSupport = ACMDRIVERDETAILS_SUPPORTF_CONVERTER;
	out->szFormat[0] = 0;
	return MMSYSERR_NOERROR;
}

static LRESULT suggest(const acm_suggestion *about)
{
	const WAVEFORMATEX *const in = about->pwfxSrc;
	WAVEFORMATEX *const out = about->pwfxDst;
	const DWORD how = about->fdwSuggest & ACM_FORMATSUGGESTF_TYPEMASK;
	WAVEFORMATEX made;
	if (!right(in) || (how & ACM_FORMATSUGGESTF_WFORMATTAG && out->wFormatTag != WAVE_FORMAT_PCM))
		return ACMERR_NOTPOSSIBLE;
	describe(&made, how & ACM_FORMATSUGGESTF_NCHANNELS ? out->nChannels : in->nChannels, how & ACM_FORMATSUGGESTF_NSAMPLESPERSEC ? out->nSamplesPerSec : in->nSamplesPerSec,
		how & ACM_FORMATSUGGESTF_WBITSPERSAMPLE ? out->wBitsPerSample : in->wBitsPerSample);
	if (!right(&made))
		return ACMERR_NOTPOSSIBLE;
	memcpy(out, &made, sizeof(PCMWAVEFORMAT));
	return MMSYSERR_NOERROR;
}

static DWORD common(DWORD a, DWORD b)
{
	while (b) {
		const DWORD rest = a % b;
		a = b, b = rest;
	}
	return a;
}
