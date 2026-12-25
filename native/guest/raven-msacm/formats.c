/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What formats the drivers have, how they are called, and which one goes well with another. */
#include "manager.h"

static void narrow(char *out, int count, const WCHAR *text)
{
	if (!WideCharToMultiByte(CP_ACP, 0, text, -1, out, count, NULL, NULL))
		out[count - 1] = 0;
}

/* The drivers a call without one asks, in order; PCM is the converter's first of all. */
typedef struct { driver_id *only, *now; BOOL converters, ended; } walk;

static driver_id *step(walk *at)
{
	if (at->ended)
		return NULL;
	if (at->only) {
		at->ended = TRUE;
		return at->only;
	}
	for (;;) {
		at->now = at->now ? next_driver(at->now) : first_driver();
		if (!at->now) {
			if (!at->converters) {
				at->ended = TRUE;
				return NULL;
			}
			at->converters = FALSE;
			continue;
		}
		if (!at->now->disabled && (!at->converters || at->now->support & ACMDRIVERDETAILS_SUPPORTF_CONVERTER))
			return at->now;
	}
}

/* ---- tags ---- */

EXPORT MMRESULT WINAPI acmFormatTagDetailsW(HACMDRIVER handle, LPACMFORMATTAGDETAILSW out, DWORD flags)
{
	const DWORD how = flags & ACM_FORMATTAGDETAILSF_QUERYMASK;
	MMRESULT result = ACMERR_NOTPOSSIBLE;
	if (!out || out->cbStruct < sizeof *out)
		return MMSYSERR_INVALPARAM;
	if (flags & ~ACM_FORMATTAGDETAILSF_QUERYMASK || how > ACM_FORMATTAGDETAILSF_LARGESTSIZE)
		return MMSYSERR_INVALFLAG;
	walk at = {.only = handle ? id_of_either(handle) : NULL, .converters = out->dwFormatTag == WAVE_FORMAT_PCM};
	if (handle && !at.only)
		return MMSYSERR_INVALHANDLE;
	if (!handle && how == ACM_FORMATTAGDETAILSF_INDEX)
		return MMSYSERR_INVALPARAM;
	for (driver_id *id; result && (id = step(&at));)
		result = (MMRESULT)ask_driver(id, ACMDM_FORMATTAG_DETAILS, out, flags);
	/* The largest size of a tag no driver has is none at all, which is no error. */
	if (result == ACMERR_NOTPOSSIBLE && how == ACM_FORMATTAGDETAILSF_LARGESTSIZE && !handle) {
		out->cbFormatSize = 0;
		result = MMSYSERR_NOERROR;
	}
	if (!result && out->dwFormatTag == WAVE_FORMAT_PCM)
		lstrcpynW(out->szFormatTag, L"PCM", ARRAYSIZE(out->szFormatTag));
	return result;
}

static void wide_tag(ACMFORMATTAGDETAILSW *out, const ACMFORMATTAGDETAILSA *in)
{
	memset(out, 0, sizeof *out);
	memcpy(out, in, offsetof(ACMFORMATTAGDETAILSA, szFormatTag));
	out->cbStruct = sizeof *out;
}

static void narrow_tag(ACMFORMATTAGDETAILSA *out, const ACMFORMATTAGDETAILSW *in)
{
	memcpy(out, in, offsetof(ACMFORMATTAGDETAILSA, szFormatTag));
	out->cbStruct = sizeof *out;
	narrow(out->szFormatTag, ARRAYSIZE(out->szFormatTag), in->szFormatTag);
}

EXPORT MMRESULT WINAPI acmFormatTagDetailsA(HACMDRIVER handle, LPACMFORMATTAGDETAILSA out, DWORD flags)
{
	ACMFORMATTAGDETAILSW wide;
	if (!out || out->cbStruct < sizeof *out)
		return MMSYSERR_INVALPARAM;
	wide_tag(&wide, out);
	const MMRESULT result = acmFormatTagDetailsW(handle, &wide, flags);
	if (!result)
		narrow_tag(out, &wide);
	return result;
}

/* Whether a driver before this one has a tag, which is then listed only for that one. */
static BOOL had_before(const driver_id *id, DWORD tag)
{
	for (driver_id *each = first_driver(); each && each != id; each = next_driver(each))
		if (!each->disabled && knows_tag(each, tag))
			return TRUE;
	return FALSE;
}

EXPORT MMRESULT WINAPI acmFormatTagEnumW(HACMDRIVER handle, LPACMFORMATTAGDETAILSW out, ACMFORMATTAGENUMCBW callback, DWORD_PTR instance, DWORD flags)
{
	if (!out || out->cbStruct < sizeof *out || out->fdwSupport || !callback)
		return MMSYSERR_INVALPARAM;
	if (flags)
		return MMSYSERR_INVALFLAG;
	walk at = {.only = handle ? id_of_either(handle) : NULL};
	if (handle && !at.only)
		return MMSYSERR_INVALHANDLE;
	for (driver_id *id; (id = step(&at));)
		for (DWORD index = 0; index < id->tags; ++index) {
			memset(out, 0, sizeof *out);
			out->cbStruct = sizeof *out, out->dwFormatTagIndex = index;
			if (ask_driver(id, ACMDM_FORMATTAG_DETAILS, out, ACM_FORMATTAGDETAILSF_INDEX) || (!handle && had_before(id, out->dwFormatTag)))
				continue;
			if (out->dwFormatTag == WAVE_FORMAT_PCM)
				lstrcpynW(out->szFormatTag, L"PCM", ARRAYSIZE(out->szFormatTag));
			if (!callback((HACMDRIVERID)id, out, instance, id->support))
				return MMSYSERR_NOERROR;
		}
	return MMSYSERR_NOERROR;
}

typedef struct { void *callback, *out; DWORD_PTR instance; } narrow_call;

static BOOL CALLBACK pass_tag(HACMDRIVERID id, ACMFORMATTAGDETAILSW *about, DWORD_PTR context, DWORD support)
{
	const narrow_call *const call = (const narrow_call *)context;
	narrow_tag(call->out, about);
	return ((ACMFORMATTAGENUMCBA)call->callback)(id, call->out, call->instance, support);
}

EXPORT MMRESULT WINAPI acmFormatTagEnumA(HACMDRIVER handle, LPACMFORMATTAGDETAILSA out, ACMFORMATTAGENUMCBA callback, DWORD_PTR instance, DWORD flags)
{
	ACMFORMATTAGDETAILSW wide;
	if (!out || out->cbStruct < sizeof *out || !callback)
		return MMSYSERR_INVALPARAM;
	narrow_call call = {(void *)callback, out, instance};
	wide_tag(&wide, out);
	return acmFormatTagEnumW(handle, &wide, pass_tag, (DWORD_PTR)&call, flags);
}

/* ---- formats ---- */

/* "22.050 kHz, 16 Bit, Stereo", where the driver has no text of its own. */
static void name_format(ACMFORMATDETAILSW *about)
{
	const WAVEFORMATEX *const format = about->pwfx;
	WCHAR bits[24] = L"", channels[24];
	if (about->szFormat[0])
		return;
	if (format->wBitsPerSample)
		wsprintfW(bits, L" %d Bit,", format->wBitsPerSample);
	if (format->nChannels > 2)
		wsprintfW(channels, L"%d Channels", format->nChannels);
	else
		lstrcpynW(channels, format->nChannels == 1 ? L"Mono" : L"Stereo", ARRAYSIZE(channels));
	wsprintfW(about->szFormat, L"%d.%03d kHz,%s %s", (int)(format->nSamplesPerSec / 1000), (int)(format->nSamplesPerSec % 1000), bits, channels);
}

EXPORT MMRESULT WINAPI acmFormatDetailsW(HACMDRIVER handle, LPACMFORMATDETAILSW out, DWORD flags)
{
	const DWORD how = flags & ACM_FORMATDETAILSF_QUERYMASK;
	MMRESULT result = ACMERR_NOTPOSSIBLE;
	if (!out || out->cbStruct < sizeof *out || !out->pwfx || out->cbwfx < sizeof(PCMWAVEFORMAT))
		return MMSYSERR_INVALPARAM;
	if (flags & ~ACM_FORMATDETAILSF_QUERYMASK || how > ACM_FORMATDETAILSF_FORMAT)
		return MMSYSERR_INVALFLAG;
	walk at = {.only = handle ? id_of_either(handle) : NULL};
	if (handle && !at.only)
		return MMSYSERR_INVALHANDLE;
	if (how == ACM_FORMATDETAILSF_FORMAT) {
		if (out->dwFormatTag != out->pwfx->wFormatTag || out->cbwfx < format_size(out->pwfx))
			return MMSYSERR_INVALPARAM;
	} else if (!handle)
		return MMSYSERR_INVALPARAM;
	out->szFormat[0] = 0;
	for (driver_id *id; result && (id = step(&at));)
		if (knows_tag(id, out->dwFormatTag))
			result = (MMRESULT)ask_driver(id, ACMDM_FORMAT_DETAILS, out, flags);
	if (!result)
		name_format(out);
	return result;
}
