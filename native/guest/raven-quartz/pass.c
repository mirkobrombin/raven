/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the seeking of renderers, which ask the filter above them. */
#include "quartz.h"

typedef struct {
	IUnknown inner;
	IMediaSeeking seeking;
	seconds position;
	LONG references;
	/* Neither is counted: both live longer. */
	IUnknown *outer;
	IPin *input;
} pass;

static pass *of_inner(IUnknown *self) { return CONTAINING_RECORD(self, pass, inner); }

static HRESULT WINAPI inner_query(IUnknown *self, REFIID iid, void **out)
{
	pass *const mine = of_inner(self);
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) ? (void *)&mine->inner : same(iid, &IID_IMediaSeeking) ? (void *)&mine->seeking :
		same(iid, &IID_IMediaPosition) || same(iid, &IID_IDispatch) ? (void *)&mine->position.position : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IUnknown_AddRef((IUnknown *)*out);
	return S_OK;
}

static ULONG WINAPI inner_reference(IUnknown *self) { return InterlockedIncrement(&of_inner(self)->references); }

static ULONG WINAPI inner_release(IUnknown *self)
{
	const ULONG left = InterlockedDecrement(&of_inner(self)->references);
	if (!left)
		LocalFree(of_inner(self));
	return left;
}

static IUnknownVtbl inner_table = {inner_query, inner_reference, inner_release};

static HRESULT query_outer(pass *self, REFIID iid, void **out) { return IUnknown_QueryInterface(self->outer, iid, out); }
static ULONG reference_outer(pass *self) { return IUnknown_AddRef(self->outer); }
static ULONG release_outer(pass *self) { return IUnknown_Release(self->outer); }

FACE_OF(pass, IMediaSeeking, seeking, query_outer, reference_outer, release_outer)

/* ---- the filter above ---- */

static HRESULT above(pass *self, IMediaSeeking **out)
{
	IPin *peer;
	HRESULT status = IPin_ConnectedTo(self->input, &peer);
	if (FAILED(status))
		return status;
	status = IPin_QueryInterface(peer, &IID_IMediaSeeking, (void **)out);
	IPin_Release(peer);
	return FAILED(status) ? E_NOTIMPL : S_OK;
}

#define PASS_ON(name, declared, method, ...) \
static HRESULT WINAPI seeking_##name declared \
{ \
	IMediaSeeking *next; \
	HRESULT status = above(of_seeking(self), &next); \
	if (SUCCEEDED(status)) { \
		status = IMediaSeeking_##method(next, ##__VA_ARGS__); \
		IMediaSeeking_Release(next); \
	} \
	return status; \
}

PASS_ON(abilities, (IMediaSeeking *self, DWORD *out), GetCapabilities, out)
PASS_ON(check, (IMediaSeeking *self, DWORD *asked), CheckCapabilities, asked)
PASS_ON(supports, (IMediaSeeking *self, const GUID *format), IsFormatSupported, format)
PASS_ON(preferred, (IMediaSeeking *self, GUID *out), QueryPreferredFormat, out)
PASS_ON(format, (IMediaSeeking *self, GUID *out), GetTimeFormat, out)
PASS_ON(uses, (IMediaSeeking *self, const GUID *format), IsUsingTimeFormat, format)
PASS_ON(set_format, (IMediaSeeking *self, const GUID *format), SetTimeFormat, format)
PASS_ON(duration, (IMediaSeeking *self, LONGLONG *out), GetDuration, out)
PASS_ON(stop, (IMediaSeeking *self, LONGLONG *out), GetStopPosition, out)
PASS_ON(current, (IMediaSeeking *self, LONGLONG *out), GetCurrentPosition, out)
PASS_ON(convert, (IMediaSeeking *self, LONGLONG *to, const GUID *target, LONGLONG from, const GUID *source), ConvertTimeFormat, to, target, from, source)
PASS_ON(set, (IMediaSeeking *self, LONGLONG *current, DWORD current_how, LONGLONG *stop, DWORD stop_how), SetPositions, current, current_how, stop, stop_how)
PASS_ON(positions, (IMediaSeeking *self, LONGLONG *current, LONGLONG *stop), GetPositions, current, stop)
PASS_ON(available, (IMediaSeeking *self, LONGLONG *earliest, LONGLONG *latest), GetAvailable, earliest, latest)
PASS_ON(set_rate, (IMediaSeeking *self, double rate), SetRate, rate)
PASS_ON(rate, (IMediaSeeking *self, double *out), GetRate, out)
PASS_ON(preroll, (IMediaSeeking *self, LONGLONG *out), GetPreroll, out)

static IMediaSeekingVtbl seeking_table = {seeking_query, seeking_reference, seeking_release, seeking_abilities, seeking_check, seeking_supports,
	seeking_preferred, seeking_format, seeking_uses, seeking_set_format, seeking_duration, seeking_stop, seeking_current, seeking_convert, seeking_set,
	seeking_positions, seeking_available, seeking_set_rate, seeking_rate, seeking_preroll};

HRESULT make_pass_through(IUnknown *outer, IPin *input, IUnknown **out)
{
	pass *const made = LocalAlloc(LPTR, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->inner.lpVtbl = &inner_table;
	made->seeking.lpVtbl = &seeking_table;
	make_seconds(&made->position, outer);
	made->references = 1;
	made->outer = outer;
	made->input = input;
	*out = &made->inner;
	return S_OK;
}
