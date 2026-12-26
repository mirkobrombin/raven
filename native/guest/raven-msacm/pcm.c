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

static LRESULT open_stream(acm_stream_instance *about)
{
	const WAVEFORMATEX *const in = about->pwfxSrc, *const out = about->pwfxDst;
	if (about->pwfltr || !right(in) || !right(out))
		return ACMERR_NOTPOSSIBLE;
	if (about->fdwOpen & ACM_STREAMOPENF_QUERY)
		return MMSYSERR_NOERROR;
	converter *const made = ALLOC(sizeof *made);
	if (!made)
		return MMSYSERR_NOMEM;
	const DWORD part = common(in->nSamplesPerSec, out->nSamplesPerSec);
	made->in_rate = in->nSamplesPerSec / part, made->out_rate = out->nSamplesPerSec / part;
	/* Each sample is taken from the middle of the span it stands for. */
	made->first = made->out_rate > made->in_rate ? (made->out_rate - 1) / 2 : made->out_rate < made->in_rate ? made->in_rate / 2 : 0;
	made->in_channels = in->nChannels, made->out_channels = out->nChannels, made->in_bits = in->wBitsPerSample, made->out_bits = out->wBitsPerSample;
	about->dwDriver = (DWORD_PTR)made;
	return MMSYSERR_NOERROR;
}

static DWORD frames_for(DWORD frames, DWORD to, DWORD from)
{
	const ULONGLONG count = (UInt32x32To64(frames, to) + from - 1) / from;
	return count > 0x3fffffff ? 0 : (DWORD)count;
}

static LRESULT size_stream(const converter *self, acm_stream_size *about)
{
	const DWORD in = self->in_channels * self->in_bits / 8, out = self->out_channels * self->out_bits / 8;
	const BOOL forward = about->fdwSize == ACM_STREAMSIZEF_SOURCE;
	const DWORD frames = forward ? frames_for(about->cbSrcLength / in, self->out_rate, self->in_rate) : frames_for(about->cbDstLength / out, self->in_rate, self->out_rate);
	if (!frames)
		return ACMERR_NOTPOSSIBLE;
	if (forward)
		about->cbDstLength = frames * out;
	else
		about->cbSrcLength = frames * in;
	return MMSYSERR_NOERROR;
}

static int sample_at(const converter *self, const BYTE *frame, int channel)
{
	return self->in_bits == 16 ? ((const SHORT UNALIGNED *)frame)[channel] : (frame[channel] - 128) * 256;
}

static LRESULT convert(const converter *self, acm_stream_header *about)
{
	const DWORD in = self->in_channels * self->in_bits / 8, out = self->out_channels * self->out_bits / 8, there = about->cbSrcLength / in, room = about->cbDstLength / out;
	DWORD made = 0;
	for (;; ++made) {
		const ULONGLONG at = (UInt32x32To64(made, self->in_rate) + self->first) / self->out_rate;
		if (at >= there || made == room)
			break;
		const BYTE *const from = about->pbSrc + (DWORD)at * in;
		BYTE *const to = about->pbDst + made * out;
		int left = sample_at(self, from, 0), right_one = self->in_channels == 2 ? sample_at(self, from, 1) : left;
		if (self->in_channels == 2 && self->out_channels == 1)
			left = max(min(left + right_one, 32767), -32768);
		for (int channel = 0; channel < self->out_channels; ++channel) {
			const int sample = channel ? right_one : left;
			if (self->out_bits == 16)
				((SHORT UNALIGNED *)to)[channel] = (SHORT)sample;
			else
				to[channel] = (BYTE)((sample >> 8) + 128);
		}
	}
	/* All of the source went, unless the room ended first: then only what the samples made stand for. */
	const ULONGLONG used = (UInt32x32To64(made, self->in_rate) + self->out_rate - 1) / self->out_rate;
	about->cbSrcLengthUsed = (made < room || used > there ? there : (DWORD)used) * in;
	about->cbDstLengthUsed = made * out;
	return MMSYSERR_NOERROR;
}

LRESULT CALLBACK pcm_driver(DWORD_PTR id, HDRVR driver, UINT message, LPARAM first, LPARAM second)
{
	const acm_stream_instance *const open = (const acm_stream_instance *)first;
	(void)id, (void)driver;
	switch (message) {
	case DRV_LOAD: case DRV_FREE: case DRV_ENABLE: case DRV_DISABLE: case DRV_CLOSE: case DRV_OPEN: return 1;
	case DRV_QUERYCONFIGURE: return 0;
	case ACMDM_DRIVER_DETAILS: return driver_details((ACMDRIVERDETAILSW *)first);
	case ACMDM_FORMATTAG_DETAILS: return tag_details((ACMFORMATTAGDETAILSW *)first, (DWORD)second);
	case ACMDM_FORMAT_DETAILS: return format_details((ACMFORMATDETAILSW *)first, (DWORD)second);
	case ACMDM_FORMAT_SUGGEST: return suggest((const acm_suggestion *)first);
	case ACMDM_STREAM_OPEN: return open_stream((acm_stream_instance *)first);
	case ACMDM_STREAM_CLOSE:
		FREE((void *)open->dwDriver);
		return MMSYSERR_NOERROR;
	case ACMDM_STREAM_SIZE: return size_stream((const converter *)open->dwDriver, (acm_stream_size *)second);
	case ACMDM_STREAM_CONVERT: return convert((const converter *)open->dwDriver, (acm_stream_header *)second);
	case ACMDM_STREAM_RESET: return MMSYSERR_NOERROR;
	}
	return message >= ACMDM_FIRST ? MMSYSERR_NOTSUPPORTED : 0;
}
