/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Filters, which change a sound without changing its format. Windows comes with none, so all there is to tell comes from drivers a program adds. */
#include "manager.h"

static void narrow(char *out, int count, const WCHAR *text)
{
	if (!WideCharToMultiByte(CP_ACP, 0, text, -1, out, count, NULL, NULL))
		out[count - 1] = 0;
}

static BOOL filters_of(const driver_id *id) { return !id->disabled && id->support & ACMDRIVERDETAILS_SUPPORTF_FILTER; }

/* Asks one driver, or each that has filters until one answers. */
static MMRESULT ask(HACMDRIVER handle, UINT message, void *about, DWORD flags)
{
	if (handle) {
		driver_id *const id = id_of_either(handle);
		return id ? (MMRESULT)ask_driver(id, message, about, flags) : MMSYSERR_INVALHANDLE;
	}
	for (driver_id *id = first_driver(); id; id = next_driver(id))
		if (filters_of(id) && !ask_driver(id, message, about, flags))
			return MMSYSERR_NOERROR;
	return ACMERR_NOTPOSSIBLE;
}

EXPORT MMRESULT WINAPI acmFilterTagDetailsW(HACMDRIVER handle, LPACMFILTERTAGDETAILSW out, DWORD flags)
{
	if (!out || out->cbStruct < sizeof *out || (!handle && flags == ACM_FILTERTAGDETAILSF_INDEX))
		return MMSYSERR_INVALPARAM;
	return flags > ACM_FILTERTAGDETAILSF_LARGESTSIZE ? MMSYSERR_INVALFLAG : ask(handle, ACMDM_FILTERTAG_DETAILS, out, flags);
}

EXPORT MMRESULT WINAPI acmFilterDetailsW(HACMDRIVER handle, LPACMFILTERDETAILSW out, DWORD flags)
{
	if (!out || out->cbStruct < sizeof *out || !out->pwfltr || out->cbwfltr < sizeof(WAVEFILTER) || (!handle && flags == ACM_FILTERDETAILSF_INDEX))
		return MMSYSERR_INVALPARAM;
	return flags > ACM_FILTERDETAILSF_FILTER ? MMSYSERR_INVALFLAG : ask(handle, ACMDM_FILTER_DETAILS, out, flags);
}

EXPORT MMRESULT WINAPI acmFilterTagEnumW(HACMDRIVER handle, LPACMFILTERTAGDETAILSW out, ACMFILTERTAGENUMCBW callback, DWORD_PTR instance, DWORD flags)
{
	driver_id *const only = handle ? id_of_either(handle) : NULL;
	if (!out || out->cbStruct < sizeof *out || out->fdwSupport || !callback)
		return MMSYSERR_INVALPARAM;
	if (flags)
		return MMSYSERR_INVALFLAG;
	if (handle && !only)
		return MMSYSERR_INVALHANDLE;
	for (driver_id *id = only ? only : first_driver(); id; id = only ? NULL : next_driver(id))
		for (DWORD index = 0; filters_of(id) && index < id->filters; ++index) {
			memset(out, 0, sizeof *out);
			out->cbStruct = sizeof *out, out->dwFilterTagIndex = index;
			if (!ask_driver(id, ACMDM_FILTERTAG_DETAILS, out, ACM_FILTERTAGDETAILSF_INDEX) && !callback((HACMDRIVERID)id, out, instance, id->support))
				return MMSYSERR_NOERROR;
		}
	return MMSYSERR_NOERROR;
}

EXPORT MMRESULT WINAPI acmFilterEnumW(HACMDRIVER handle, LPACMFILTERDETAILSW out, ACMFILTERENUMCBW callback, DWORD_PTR instance, DWORD flags)
{
	driver_id *const only = handle ? id_of_either(handle) : NULL;
	if (!out || out->cbStruct < sizeof *out || !out->pwfltr || out->cbwfltr < sizeof(WAVEFILTER) || out->fdwSupport || !callback)
		return MMSYSERR_INVALPARAM;
	if (flags & ~ACM_FILTERENUMF_DWFILTERTAG)
		return MMSYSERR_INVALFLAG;
	if (handle && !only)
		return MMSYSERR_INVALHANDLE;
	WAVEFILTER *const room = out->pwfltr;
	const DWORD size = out->cbwfltr, wanted = room->dwFilterTag;
	for (driver_id *id = only ? only : first_driver(); id; id = only ? NULL : next_driver(id))
		for (DWORD tag_index = 0; filters_of(id) && tag_index < id->filters; ++tag_index) {
			ACMFILTERTAGDETAILSW tag;
			memset(&tag, 0, sizeof tag);
			tag.cbStruct = sizeof tag, tag.dwFilterTagIndex = tag_index;
			if (ask_driver(id, ACMDM_FILTERTAG_DETAILS, &tag, ACM_FILTERTAGDETAILSF_INDEX) || (flags && tag.dwFilterTag != wanted))
				continue;
			for (DWORD index = 0; index < tag.cStandardFilters; ++index) {
				memset(room, 0, size);
				memset(out, 0, sizeof *out);
				out->cbStruct = sizeof *out, out->dwFilterIndex = index, out->dwFilterTag = tag.dwFilterTag, out->pwfltr = room, out->cbwfltr = size;
				if (!ask_driver(id, ACMDM_FILTER_DETAILS, out, ACM_FILTERDETAILSF_INDEX) && !callback((HACMDRIVERID)id, out, instance, id->support))
					return MMSYSERR_NOERROR;
			}
		}
	return MMSYSERR_NOERROR;
}

/* ---- the same in the program's code page ---- */

static void wide_tag(ACMFILTERTAGDETAILSW *out, const ACMFILTERTAGDETAILSA *in)
{
	memset(out, 0, sizeof *out);
	memcpy(out, in, offsetof(ACMFILTERTAGDETAILSA, szFilterTag));
	out->cbStruct = sizeof *out;
}
