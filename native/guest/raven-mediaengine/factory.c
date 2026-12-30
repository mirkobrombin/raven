/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The class through which programs make engines, and the small objects engines answer with. */
#include "engine.h"

static LONG objects;

/* ---- Ranges of time, in order and apart from each other ---- */

typedef struct {
	double start, end;
} span;

typedef struct {
	IMFMediaTimeRange face;
	LONG references;
	DWORD count, room;
	span *spans;
} range;

#define RANGE(face) ((range *)(face))

static HRESULT WINAPI range_query(IMFMediaTimeRange *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFMediaTimeRange) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFMediaTimeRange_AddRef(face);
	return S_OK;
}
static ULONG WINAPI range_reference(IMFMediaTimeRange *face) { return InterlockedIncrement(&RANGE(face)->references); }
static ULONG WINAPI range_release(IMFMediaTimeRange *face)
{
	const LONG left = InterlockedDecrement(&RANGE(face)->references);
	if (!left) {
		drop(RANGE(face)->spans);
		drop(face);
		InterlockedDecrement(&objects);
	}
	return left;
}
static DWORD WINAPI range_length(IMFMediaTimeRange *face) { return RANGE(face)->count; }
static HRESULT WINAPI range_start(IMFMediaTimeRange *face, DWORD index, double *out)
{
	if (!out)
		return E_POINTER;
	if (index >= RANGE(face)->count)
		return E_INVALIDARG;
	*out = RANGE(face)->spans[index].start;
	return S_OK;
}
static HRESULT WINAPI range_end(IMFMediaTimeRange *face, DWORD index, double *out)
{
	if (!out)
		return E_POINTER;
	if (index >= RANGE(face)->count)
		return E_INVALIDARG;
	*out = RANGE(face)->spans[index].end;
	return S_OK;
}
static WINBOOL WINAPI range_contains(IMFMediaTimeRange *face, double time)
{
	for (DWORD index = 0; index < RANGE(face)->count; ++index)
		if (time >= RANGE(face)->spans[index].start && time <= RANGE(face)->spans[index].end)
			return TRUE;
	return FALSE;
}
