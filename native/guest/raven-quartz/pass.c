/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the seeking of renderers, which ask the filter above them. */
#include "quartz.h"

typedef struct {
	joint joint;
	IMediaSeeking seeking;
	seconds position;
	/* Not counted, as it lives longer. */
	IPin *input;
} pass;

static HRESULT query_pass(pass *self, REFIID iid, void **out) { return query_joint(&self->joint, iid, out); }
static ULONG reference_pass(pass *self) { return reference_joint(&self->joint); }
static ULONG release_pass(pass *self) { return release_joint(&self->joint); }

static HRESULT find_in_pass(void *owner, REFIID iid, void **out)
{
	pass *const mine = owner;
	*out = same(iid, &IID_IMediaSeeking) ? (void *)&mine->seeking : same(iid, &IID_IMediaPosition) || same(iid, &IID_IDispatch) ? (void *)&mine->position.position : NULL;
	return *out ? reference_pass(mine), S_OK : E_NOINTERFACE;
}

static void destroy_pass(void *owner) { LocalFree(owner); }

FACE_OF(pass, IMediaSeeking, seeking, query_pass, reference_pass, release_pass)

/* ---- the filter above ---- */

static HRESULT above(pass *self, IMediaSeeking **out)
{
	IPin *peer;
	HRESULT status = IPin_ConnectedTo(self->input, &peer);
	if (FAILED(status))
		return E_NOTIMPL;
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
	open_joint(&made->joint, made, outer, find_in_pass, destroy_pass);
	made->seeking.lpVtbl = &seeking_table;
	make_seconds(&made->position, made->joint.whole);
	made->input = input;
	*out = &made->joint.own;
	return S_OK;
}

/* ---- the class ---- */

/* The same for filters of programs, which make the object as a part of themselves and tell it their input pin. */
typedef struct {
	joint joint;
	ISeekingPassThru face;
	IUnknown *seeking;
} passer;

static HRESULT query_passer(passer *self, REFIID iid, void **out) { return query_joint(&self->joint, iid, out); }
static ULONG reference_passer(passer *self) { return reference_joint(&self->joint); }
static ULONG release_passer(passer *self) { return release_joint(&self->joint); }

FACE_OF(passer, ISeekingPassThru, face, query_passer, reference_passer, release_passer)

static HRESULT WINAPI face_start(ISeekingPassThru *self, BOOL shows, IPin *input)
{
	passer *const mine = of_face(self);
	(void)shows;
	return mine->seeking ? E_FAIL : make_pass_through(mine->joint.whole, input, &mine->seeking);
}

static ISeekingPassThruVtbl face_table = {face_query, face_reference, face_release, face_start};

static HRESULT find_in_passer(void *owner, REFIID iid, void **out)
{
	passer *const mine = owner;
	if (!same(iid, &IID_ISeekingPassThru))
		return mine->seeking ? IUnknown_QueryInterface(mine->seeking, iid, out) : E_NOINTERFACE;
	*out = &mine->face;
	return reference_passer(mine), S_OK;
}

static void destroy_passer(void *owner)
{
	passer *const mine = owner;
	if (mine->seeking)
		IUnknown_Release(mine->seeking);
	LocalFree(mine);
}

HRESULT make_passer(IUnknown *outer, REFIID iid, void **out)
{
	passer *const made = LocalAlloc(LPTR, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &face_table;
	open_joint(&made->joint, made, outer, find_in_passer, destroy_passer);
	return hand_out(&made->joint, iid, out);
}
