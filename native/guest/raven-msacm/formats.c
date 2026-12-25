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
