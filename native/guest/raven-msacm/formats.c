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

static void wide_format(ACMFORMATDETAILSW *out, const ACMFORMATDETAILSA *in)
{
	memset(out, 0, sizeof *out);
	out->cbStruct = sizeof *out, out->dwFormatIndex = in->dwFormatIndex, out->dwFormatTag = in->dwFormatTag, out->fdwSupport = in->fdwSupport, out->pwfx = in->pwfx, out->cbwfx = in->cbwfx;
}

static void narrow_format(ACMFORMATDETAILSA *out, const ACMFORMATDETAILSW *in)
{
	out->cbStruct = sizeof *out, out->dwFormatIndex = in->dwFormatIndex, out->dwFormatTag = in->dwFormatTag, out->fdwSupport = in->fdwSupport, out->pwfx = in->pwfx, out->cbwfx = in->cbwfx;
	narrow(out->szFormat, ARRAYSIZE(out->szFormat), in->szFormat);
}

EXPORT MMRESULT WINAPI acmFormatDetailsA(HACMDRIVER handle, LPACMFORMATDETAILSA out, DWORD flags)
{
	ACMFORMATDETAILSW wide;
	if (!out || out->cbStruct < sizeof *out)
		return MMSYSERR_INVALPARAM;
	wide_format(&wide, out);
	const MMRESULT result = acmFormatDetailsW(handle, &wide, flags);
	if (!result)
		narrow_format(out, &wide);
	return result;
}

/* ---- the ones that go together ---- */

EXPORT MMRESULT WINAPI acmFormatSuggest(HACMDRIVER handle, LPWAVEFORMATEX from, LPWAVEFORMATEX to, DWORD room, DWORD flags)
{
	const DWORD how = flags & ACM_FORMATSUGGESTF_TYPEMASK;
	MMRESULT result = ACMERR_NOTPOSSIBLE;
	if (!from || !to || room < sizeof(PCMWAVEFORMAT))
		return MMSYSERR_INVALPARAM;
	if (flags & ~(ACM_FORMATSUGGESTF_WFORMATTAG | ACM_FORMATSUGGESTF_NCHANNELS | ACM_FORMATSUGGESTF_NSAMPLESPERSEC | ACM_FORMATSUGGESTF_WBITSPERSAMPLE))
		return MMSYSERR_INVALFLAG;
	const DWORD tag = how & ACM_FORMATSUGGESTF_WFORMATTAG && to->wFormatTag != WAVE_FORMAT_PCM ? to->wFormatTag : from->wFormatTag;
	const acm_suggestion about = {sizeof about, flags, from, format_size(from), to, room};
	walk at = {.only = handle ? id_of_either(handle) : NULL, .converters = tag == WAVE_FORMAT_PCM};
	if (handle && !at.only)
		return MMSYSERR_INVALHANDLE;
	for (driver_id *id; result && (id = step(&at));)
		if (knows_tag(id, tag))
			result = (MMRESULT)ask_driver(id, ACMDM_FORMAT_SUGGEST, &about, 0);
	return result == MMSYSERR_NOTSUPPORTED ? ACMERR_NOTPOSSIBLE : result;
}

/* What a program looks for in a list of formats. */
typedef struct {
	const WAVEFORMATEX *like;
	ACMFORMATDETAILSW *out;
	ACMFORMATENUMCBW callback;
	DWORD_PTR instance;
	DWORD flags;
} search;

static BOOL wanted(driver_id *id, const search *about)
{
	const WAVEFORMATEX *const like = about->like, *const format = about->out->pwfx;
	if ((about->flags & ACM_FORMATENUMF_NCHANNELS && format->nChannels != like->nChannels) || (about->flags & ACM_FORMATENUMF_NSAMPLESPERSEC && format->nSamplesPerSec != like->nSamplesPerSec) ||
		(about->flags & ACM_FORMATENUMF_WBITSPERSAMPLE && format->wBitsPerSample != like->wBitsPerSample))
		return FALSE;
	if (!(about->flags & ACM_FORMATENUMF_CONVERT))
		return TRUE;
	open_driver *driver;
	if (open_instance(id, &driver))
		return FALSE;
	const BOOL converts = !acmStreamOpen(NULL, (HACMDRIVER)driver, (WAVEFORMATEX *)like, (WAVEFORMATEX *)format, NULL, 0, 0, ACM_STREAMOPENF_QUERY | ACM_STREAMOPENF_NONREALTIME);
	close_instance(driver);
	return converts;
}

static void begin_format(const search *about, DWORD index, DWORD tag)
{
	ACMFORMATDETAILSW *const out = about->out;
	WAVEFORMATEX *const room = out->pwfx;
	const DWORD size = out->cbwfx;
	memset(room, 0, size);
	memset(out, 0, sizeof *out);
	out->cbStruct = sizeof *out, out->dwFormatIndex = index, out->dwFormatTag = tag, out->pwfx = room, out->cbwfx = size;
}

static BOOL show(driver_id *id, const search *about)
{
	name_format(about->out);
	return about->callback((HACMDRIVERID)id, about->out, about->instance, id->support);
}

/* The formats of a tag that a driver has; FALSE when the program has seen enough. */
static BOOL list_tag(driver_id *id, const search *about, const ACMFORMATTAGDETAILSW *tag)
{
	if (about->flags & ACM_FORMATENUMF_SUGGEST) {
		/* Only the one the driver would take itself. */
		begin_format(about, 0, tag->dwFormatTag);
		about->out->pwfx->wFormatTag = (WORD)tag->dwFormatTag;
		const acm_suggestion ask = {sizeof ask, ACM_FORMATSUGGESTF_WFORMATTAG, (WAVEFORMATEX *)about->like, format_size(about->like), about->out->pwfx, about->out->cbwfx};
		if (ask_driver(id, ACMDM_FORMAT_SUGGEST, &ask, 0) || ask_driver(id, ACMDM_FORMAT_DETAILS, about->out, ACM_FORMATDETAILSF_FORMAT))
			return TRUE;
		return !wanted(id, about) || show(id, about);
	}
	for (DWORD index = 0; index < tag->cStandardFormats; ++index) {
		begin_format(about, index, tag->dwFormatTag);
		if (!ask_driver(id, ACMDM_FORMAT_DETAILS, about->out, ACM_FORMATDETAILSF_INDEX) && wanted(id, about) && !show(id, about))
			return FALSE;
	}
	return TRUE;
}

/* The driver that has the most formats of a tag, which is the one asked for the tag's when a program names none. */
static driver_id *richest(DWORD tag)
{
	driver_id *best = NULL;
	DWORD most = 0;
	for (driver_id *id = first_driver(); id; id = next_driver(id)) {
		ACMFORMATTAGDETAILSW about;
		memset(&about, 0, sizeof about);
		about.cbStruct = sizeof about, about.dwFormatTag = tag;
		if (!id->disabled && !ask_driver(id, ACMDM_FORMATTAG_DETAILS, &about, ACM_FORMATTAGDETAILSF_FORMATTAG) && about.cStandardFormats > most)
			most = about.cStandardFormats, best = id;
	}
	return best;
}

EXPORT MMRESULT WINAPI acmFormatEnumW(HACMDRIVER handle, LPACMFORMATDETAILSW out, ACMFORMATENUMCBW callback, DWORD_PTR instance, DWORD flags)
{
	const DWORD looks = ACM_FORMATENUMF_WFORMATTAG | ACM_FORMATENUMF_NCHANNELS | ACM_FORMATENUMF_NSAMPLESPERSEC | ACM_FORMATENUMF_WBITSPERSAMPLE | ACM_FORMATENUMF_CONVERT | ACM_FORMATENUMF_SUGGEST;
	const DWORD ways = ACM_FORMATENUMF_INPUT | ACM_FORMATENUMF_OUTPUT;
	if (!out || out->cbStruct < sizeof *out || !out->pwfx || out->cbwfx < sizeof(PCMWAVEFORMAT) || !callback)
		return MMSYSERR_INVALPARAM;
	/* A list of a device's own formats says whether those are for recording or for playing. */
	if (flags & ~(looks | ways | ACM_FORMATENUMF_HARDWARE) || (flags & ACM_FORMATENUMF_HARDWARE && !(flags & ways)))
		return MMSYSERR_INVALFLAG;
	walk at = {.only = handle ? id_of_either(handle) : NULL};
	if (handle && !at.only)
		return MMSYSERR_INVALHANDLE;
	const DWORD tag_wanted = out->pwfx->wFormatTag;
	if (!handle && flags & ACM_FORMATENUMF_WFORMATTAG && !(at.only = richest(tag_wanted)))
		return MMSYSERR_NOERROR;
	WAVEFORMATEX *const like = ALLOC(out->cbwfx + sizeof(WAVEFORMATEX));
	if (!like)
		return MMSYSERR_NOMEM;
	memcpy(like, out->pwfx, out->cbwfx);
	const search about = {like, out, callback, instance, flags};
	BOOL more = TRUE;
	for (driver_id *id; more && (id = step(&at));)
		for (DWORD index = 0; more && index < id->tags; ++index) {
			ACMFORMATTAGDETAILSW tag;
			memset(&tag, 0, sizeof tag);
			tag.cbStruct = sizeof tag, tag.dwFormatTagIndex = index;
			if (!ask_driver(id, ACMDM_FORMATTAG_DETAILS, &tag, ACM_FORMATTAGDETAILSF_INDEX) && tag.cbFormatSize <= out->cbwfx && (!(flags & ACM_FORMATENUMF_WFORMATTAG) || tag.dwFormatTag == tag_wanted))
				more = list_tag(id, &about, &tag);
		}
	FREE(like);
	return MMSYSERR_NOERROR;
}

static BOOL CALLBACK pass_format(HACMDRIVERID id, ACMFORMATDETAILSW *about, DWORD_PTR context, DWORD support)
{
	const narrow_call *const call = (const narrow_call *)context;
	narrow_format(call->out, about);
	return ((ACMFORMATENUMCBA)call->callback)(id, call->out, call->instance, support);
}

EXPORT MMRESULT WINAPI acmFormatEnumA(HACMDRIVER handle, LPACMFORMATDETAILSA out, ACMFORMATENUMCBA callback, DWORD_PTR instance, DWORD flags)
{
	ACMFORMATDETAILSW wide;
	if (!out || out->cbStruct < sizeof *out || !callback)
		return MMSYSERR_INVALPARAM;
	narrow_call call = {(void *)callback, out, instance};
	wide_format(&wide, out);
	return acmFormatEnumW(handle, &wide, pass_format, (DWORD_PTR)&call, flags);
}
