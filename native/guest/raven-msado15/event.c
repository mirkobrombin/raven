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

static HRESULT WINAPI point_Unadvise(IConnectionPoint *face, DWORD cookie)
{
	struct sinks *const all = CONTAINING_RECORD(face, point, face)->of;
	int index;
	for (index = 0; index < all->count; ++index)
		if (all->listeners[index].cookie == cookie) {
			IUnknown *const who = all->listeners[index].who;
			all->listeners[index] = all->listeners[--all->count];
			IUnknown_Release(who);
			return S_OK;
		}
	return CONNECT_E_NOCONNECTION;
}

/* The listeners of one point, copied: they may come and go while they are told of. */
typedef struct {
	IEnumConnections face;
	LONG references;
	int count, next;
	CONNECTDATA items[1];
} connections;

static HRESULT WINAPI connections_QueryInterface(IEnumConnections *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IEnumConnections) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumConnections_AddRef(face);
	return S_OK;
}

static ULONG WINAPI connections_AddRef(IEnumConnections *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, connections, face)->references); }

static ULONG WINAPI connections_Release(IEnumConnections *face)
{
	connections *const self = CONTAINING_RECORD(face, connections, face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		while (self->count) {
			IUnknown *const who = self->items[--self->count].pUnk;
			IUnknown_Release(who);
		}
		release_memory(self);
	}
	return left;
}

static HRESULT WINAPI connections_Next(IEnumConnections *face, ULONG count, CONNECTDATA *out, ULONG *given)
{
	connections *const self = CONTAINING_RECORD(face, connections, face);
	ULONG got = 0;
	if (!out)
		return E_POINTER;
	for (; got < count && self->next < self->count; ++got) {
		out[got] = self->items[self->next++];
		IUnknown_AddRef(out[got].pUnk);
	}
	if (given)
		*given = got;
	return got == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI connections_Skip(IEnumConnections *face, ULONG count)
{
	connections *const self = CONTAINING_RECORD(face, connections, face);
	const ULONG left = self->count - self->next;
	self->next += min(count, left);
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI connections_Reset(IEnumConnections *face)
{
	CONTAINING_RECORD(face, connections, face)->next = 0;
	return S_OK;
}

static HRESULT WINAPI connections_Clone(IEnumConnections *face, IEnumConnections **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static IEnumConnectionsVtbl connections_methods = {connections_QueryInterface, connections_AddRef, connections_Release, connections_Next, connections_Skip,
	connections_Reset, connections_Clone};
