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

/* Spans that touch the new one become part of it. */
static HRESULT WINAPI range_add(IMFMediaTimeRange *face, double start, double end)
{
	range *const self = RANGE(face);
	DWORD first = 0, after;
	if (!(start <= end))
		return E_INVALIDARG;
	if (self->count == self->room) {
		span *const more = grab((self->room + 8) * sizeof *more);
		if (!more)
			return E_OUTOFMEMORY;
		CopyMemory(more, self->spans, self->count * sizeof *more);
		drop(self->spans);
		self->spans = more;
		self->room += 8;
	}
	while (first < self->count && self->spans[first].end < start)
		++first;
	for (after = first; after < self->count && self->spans[after].start <= end; ++after) {
		start = min(start, self->spans[after].start);
		end = max(end, self->spans[after].end);
	}
	MoveMemory(self->spans + first + 1, self->spans + after, (self->count - after) * sizeof *self->spans);
	self->spans[first] = (span){start, end};
	self->count += 1 - (after - first);
	return S_OK;
}
static HRESULT WINAPI range_clear(IMFMediaTimeRange *face)
{
	RANGE(face)->count = 0;
	return S_OK;
}

static IMFMediaTimeRangeVtbl range_table = {range_query, range_reference, range_release, range_length, range_start, range_end, range_contains,
	range_add, range_clear};

HRESULT make_range(IMFMediaTimeRange **out)
{
	range *const self = grab(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &range_table;
	self->references = 1;
	InterlockedIncrement(&objects);
	*out = &self->face;
	return S_OK;
}

/* ---- Errors ---- */

typedef struct {
	IMFMediaError face;
	LONG references;
	MF_MEDIA_ENGINE_ERR code;
	HRESULT cause;
} failure;

#define FAILURE(face) ((failure *)(face))

static HRESULT WINAPI failure_query(IMFMediaError *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFMediaError) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFMediaError_AddRef(face);
	return S_OK;
}
static ULONG WINAPI failure_reference(IMFMediaError *face) { return InterlockedIncrement(&FAILURE(face)->references); }
static ULONG WINAPI failure_release(IMFMediaError *face)
{
	const LONG left = InterlockedDecrement(&FAILURE(face)->references);
	if (!left) {
		drop(face);
		InterlockedDecrement(&objects);
	}
	return left;
}
static USHORT WINAPI failure_code(IMFMediaError *face) { return FAILURE(face)->code; }
static HRESULT WINAPI failure_cause(IMFMediaError *face) { return FAILURE(face)->cause; }
static HRESULT WINAPI failure_set_code(IMFMediaError *face, MF_MEDIA_ENGINE_ERR code)
{
	if ((unsigned)code > MF_MEDIA_ENGINE_ERR_ENCRYPTED)
		return E_INVALIDARG;
	FAILURE(face)->code = code;
	return S_OK;
}
static HRESULT WINAPI failure_set_cause(IMFMediaError *face, HRESULT cause)
{
	FAILURE(face)->cause = cause;
	return S_OK;
}

static IMFMediaErrorVtbl failure_table = {failure_query, failure_reference, failure_release, failure_code, failure_cause, failure_set_code,
	failure_set_cause};

HRESULT make_error(IMFMediaError **out)
{
	failure *const self = grab(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &failure_table;
	self->references = 1;
	InterlockedIncrement(&objects);
	*out = &self->face;
	return S_OK;
}

/* ---- The class ---- */

static ULONG WINAPI makers_reference(IMFMediaEngineClassFactory *face) { return InterlockedIncrement(&objects) + 1; }
static ULONG WINAPI makers_release(IMFMediaEngineClassFactory *face) { return InterlockedDecrement(&objects) + 1; }
static HRESULT WINAPI makers_query(IMFMediaEngineClassFactory *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFMediaEngineClassFactory) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	makers_reference(face);
	return S_OK;
}
static HRESULT WINAPI makers_engine(IMFMediaEngineClassFactory *face, DWORD flags, IMFAttributes *attributes, IMFMediaEngine **out)
{
	return make_engine(flags, attributes, out);
}
static HRESULT WINAPI makers_range(IMFMediaEngineClassFactory *face, IMFMediaTimeRange **out) { return out ? make_range(out) : E_POINTER; }
static HRESULT WINAPI makers_error(IMFMediaEngineClassFactory *face, IMFMediaError **out) { return out ? make_error(out) : E_POINTER; }

static IMFMediaEngineClassFactoryVtbl makers_table = {makers_query, makers_reference, makers_release, makers_engine, makers_range, makers_error};
static IMFMediaEngineClassFactory makers = {&makers_table};

static HRESULT WINAPI class_query(IClassFactory *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IClassFactory) ? face : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI class_reference(IClassFactory *face) { return 2; }
static ULONG WINAPI class_release(IClassFactory *face) { return 1; }
static HRESULT WINAPI class_create(IClassFactory *face, IUnknown *outer, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : makers_query(&makers, iid, out);
}
static HRESULT WINAPI class_lock(IClassFactory *face, WINBOOL lock)
{
	lock ? InterlockedIncrement(&objects) : InterlockedDecrement(&objects);
	return S_OK;
}
static IClassFactoryVtbl class_table = {class_query, class_reference, class_release, class_create, class_lock};
static IClassFactory class = {&class_table};

EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID wanted, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return IsEqualGUID(wanted, &CLSID_MFMediaEngineClassFactory) ? class_query(&class, iid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

/* The engines' threads run this library's code for as long as they like. */
EXPORT HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
