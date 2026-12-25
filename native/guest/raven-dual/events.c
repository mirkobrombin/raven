/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dual objects: the connection point of an object with events, and the description of its events scripts find handlers by. */
#include "events.h"
#include <oleauto.h>
#include <olectl.h>
#include <stddef.h>

#define PART(face, name) ((event_part *)((char *)(face) - offsetof(event_part, name)))

enum { LISTENERS = ARRAYSIZE(((event_part *)0)->listeners), VALUES = 8 };

/* ---- the one point there is, for those who walk them all ---- */

typedef struct {
	IEnumConnectionPoints face;
	LONG references;
	IConnectionPoint *point;
	BOOL given;
} walk;

static HRESULT walk_new(IConnectionPoint *point, BOOL given, IEnumConnectionPoints **out);

static HRESULT WINAPI walk_QueryInterface(IEnumConnectionPoints *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IEnumConnectionPoints) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumConnectionPoints_AddRef(face);
	return S_OK;
}

static ULONG WINAPI walk_AddRef(IEnumConnectionPoints *face) { return (ULONG)InterlockedIncrement(&((walk *)face)->references); }

static ULONG WINAPI walk_Release(IEnumConnectionPoints *face)
{
	walk *const self = (walk *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		IConnectionPoint_Release(self->point);
		release_memory(self);
	}
	return (ULONG)left;
}

static HRESULT WINAPI walk_Next(IEnumConnectionPoints *face, ULONG count, IConnectionPoint **out, ULONG *got)
{
	walk *const self = (walk *)face;
	const ULONG gives = count && !self->given;
	if (gives) {
		*out = self->point;
		IConnectionPoint_AddRef(self->point);
		self->given = TRUE;
	}
	if (got)
		*got = gives;
	return gives == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI walk_Skip(IEnumConnectionPoints *face, ULONG count)
{
	walk *const self = (walk *)face;
	const ULONG left = self->given ? 0 : 1;
	self->given |= count != 0;
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI walk_Reset(IEnumConnectionPoints *face) { return ((walk *)face)->given = FALSE, S_OK; }
static HRESULT WINAPI walk_Clone(IEnumConnectionPoints *face, IEnumConnectionPoints **out) { return walk_new(((walk *)face)->point, ((walk *)face)->given, out); }

static HRESULT walk_new(IConnectionPoint *point, BOOL given, IEnumConnectionPoints **out)
{
	static IEnumConnectionPointsVtbl methods = {walk_QueryInterface, walk_AddRef, walk_Release, walk_Next, walk_Skip, walk_Reset, walk_Clone};
	walk *const made = allocate(sizeof *made);
	*out = &made->face;
	if (!made)
		return *out = NULL, E_OUTOFMEMORY;
	made->face.lpVtbl = &methods;
	made->references = 1;
	made->point = point;
	made->given = given;
	IConnectionPoint_AddRef(point);
	return S_OK;
}

/* ---- the container ---- */

static HRESULT WINAPI container_QueryInterface(IConnectionPointContainer *face, REFIID riid, void **out)
{
	return thing_QueryInterface(PART(face, container)->owner, riid, out);
}

static ULONG WINAPI container_AddRef(IConnectionPointContainer *face) { return thing_AddRef(PART(face, container)->owner); }
static ULONG WINAPI container_Release(IConnectionPointContainer *face) { return thing_Release(PART(face, container)->owner); }

static HRESULT WINAPI container_EnumConnectionPoints(IConnectionPointContainer *face, IEnumConnectionPoints **out)
{
	return out ? walk_new(&PART(face, container)->point, FALSE, out) : E_POINTER;
}

static HRESULT WINAPI container_FindConnectionPoint(IConnectionPointContainer *face, REFIID riid, IConnectionPoint **out)
{
	event_part *const self = PART(face, container);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualGUID(riid, self->kind->face) && !IsEqualGUID(riid, &IID_IDispatch))
		return CONNECT_E_NOCONNECTION;
	*out = &self->point;
	thing_AddRef(self->owner);
	return S_OK;
}

/* ---- the point ---- */

static HRESULT WINAPI point_QueryInterface(IConnectionPoint *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IConnectionPoint) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IConnectionPoint_AddRef(face);
	return S_OK;
}

static ULONG WINAPI point_AddRef(IConnectionPoint *face) { return thing_AddRef(PART(face, point)->owner); }
static ULONG WINAPI point_Release(IConnectionPoint *face) { return thing_Release(PART(face, point)->owner); }

static HRESULT WINAPI point_GetConnectionInterface(IConnectionPoint *face, IID *out)
{
	if (!out)
		return E_POINTER;
	*out = *PART(face, point)->kind->face;
	return S_OK;
}

static HRESULT WINAPI point_GetConnectionPointContainer(IConnectionPoint *face, IConnectionPointContainer **out)
{
	event_part *const self = PART(face, point);
	if (!out)
		return E_POINTER;
	*out = &self->container;
	thing_AddRef(self->owner);
	return S_OK;
}

static HRESULT WINAPI point_Advise(IConnectionPoint *face, IUnknown *listener, DWORD *cookie)
{
	event_part *const self = PART(face, point);
	IDispatch *known = NULL;
	int index;
	if (!listener || !cookie)
		return E_POINTER;
	*cookie = 0;
	if (FAILED(IUnknown_QueryInterface(listener, self->kind->face, (void **)&known)) && FAILED(IUnknown_QueryInterface(listener, &IID_IDispatch, (void **)&known)))
		return CONNECT_E_CANNOTCONNECT;
	for (index = 0; index < LISTENERS; ++index)
		if (!InterlockedCompareExchangePointer((void **)&self->listeners[index], known, NULL)) {
			*cookie = (DWORD)index + 1;
			return S_OK;
		}
	IDispatch_Release(known);
	return CONNECT_E_ADVISELIMIT;
}

static HRESULT WINAPI point_Unadvise(IConnectionPoint *face, DWORD cookie)
{
	IDispatch *const known = cookie && cookie <= LISTENERS ? InterlockedExchangePointer((void **)&PART(face, point)->listeners[cookie - 1], NULL) : NULL;
	if (!known)
		return CONNECT_E_NOCONNECTION;
	IDispatch_Release(known);
	return S_OK;
}

static HRESULT WINAPI point_EnumConnections(IConnectionPoint *face, IEnumConnections **out) { return E_NOTIMPL; }

/* ---- the description ---- */

static HRESULT WINAPI class_QueryInterface(IProvideClassInfo2 *face, REFIID riid, void **out) { return thing_QueryInterface(PART(face, class)->owner, riid, out); }
static ULONG WINAPI class_AddRef(IProvideClassInfo2 *face) { return thing_AddRef(PART(face, class)->owner); }
static ULONG WINAPI class_Release(IProvideClassInfo2 *face) { return thing_Release(PART(face, class)->owner); }
