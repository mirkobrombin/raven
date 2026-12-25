/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: events. Listeners come through connection points, by the dispatch interface scripts use or by the one with a table
 * of functions; both get the same arguments. */
#include "ado.h"

typedef struct {
	IUnknown *who;
	DWORD cookie;
	/* A listener with a table of functions, not one that is invoked. */
	BOOL direct;
} listener;

typedef struct {
	IConnectionPoint face;
	struct sinks *of;
	const IID *iid;
} point;

struct sinks {
	point points[2];
	IConnectionPointContainer *owner;
	listener *listeners;
	int count, room;
	DWORD last;
};

static HRESULT WINAPI point_QueryInterface(IConnectionPoint *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IConnectionPoint) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IConnectionPoint_AddRef(face);
	return S_OK;
}

static ULONG WINAPI point_AddRef(IConnectionPoint *face)
{
	return IConnectionPointContainer_AddRef(CONTAINING_RECORD(face, point, face)->of->owner);
}

static ULONG WINAPI point_Release(IConnectionPoint *face)
{
	return IConnectionPointContainer_Release(CONTAINING_RECORD(face, point, face)->of->owner);
}

static HRESULT WINAPI point_GetConnectionInterface(IConnectionPoint *face, IID *out)
{
	if (!out)
		return E_POINTER;
	*out = *CONTAINING_RECORD(face, point, face)->iid;
	return S_OK;
}

static HRESULT WINAPI point_GetConnectionPointContainer(IConnectionPoint *face, IConnectionPointContainer **out)
{
	if (!out)
		return E_POINTER;
	*out = CONTAINING_RECORD(face, point, face)->of->owner;
	IConnectionPointContainer_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI point_Advise(IConnectionPoint *face, IUnknown *who, DWORD *cookie)
{
	point *const self = CONTAINING_RECORD(face, point, face);
	struct sinks *const all = self->of;
	const BOOL direct = self == all->points + 1;
	IUnknown *known;
	if (!who || !cookie)
		return E_POINTER;
	*cookie = 0;
	if (FAILED(IUnknown_QueryInterface(who, self->iid, (void **)&known)) &&
		(direct || FAILED(IUnknown_QueryInterface(who, &IID_IDispatch, (void **)&known))))
		return CONNECT_E_CANNOTCONNECT;
	if (all->count == all->room) {
		listener *const grown = allocate((all->room + 4) * sizeof *grown);
		if (!grown) {
			IUnknown_Release(known);
			return E_OUTOFMEMORY;
		}
		CopyMemory(grown, all->listeners, all->count * sizeof *grown);
		release_memory(all->listeners);
		all->listeners = grown;
		all->room += 4;
	}
	all->listeners[all->count].who = known;
	all->listeners[all->count].direct = direct;
	*cookie = all->listeners[all->count++].cookie = ++all->last;
	return S_OK;
}
