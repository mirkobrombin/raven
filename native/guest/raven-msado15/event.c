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

static HRESULT WINAPI point_EnumConnections(IConnectionPoint *face, IEnumConnections **out)
{
	const point *const self = CONTAINING_RECORD(face, point, face);
	const struct sinks *const all = self->of;
	connections *made;
	int index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(made = allocate(FIELD_OFFSET(connections, items) + (all->count + 1) * sizeof *made->items)))
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &connections_methods;
	made->references = 1;
	for (index = 0; index < all->count; ++index)
		if (all->listeners[index].direct == (self == all->points + 1)) {
			made->items[made->count].pUnk = all->listeners[index].who;
			made->items[made->count++].dwCookie = all->listeners[index].cookie;
			IUnknown_AddRef(all->listeners[index].who);
		}
	*out = &made->face;
	return S_OK;
}

static IConnectionPointVtbl point_methods = {point_QueryInterface, point_AddRef, point_Release, point_GetConnectionInterface,
	point_GetConnectionPointContainer, point_Advise, point_Unadvise, point_EnumConnections};

static HRESULT start(struct sinks **self, IConnectionPointContainer *owner, int which)
{
	int index;
	if (*self)
		return S_OK;
	if (!(*self = allocate(sizeof **self)))
		return E_OUTOFMEMORY;
	(*self)->owner = owner;
	for (index = 0; index < 2; ++index) {
		(*self)->points[index].face.lpVtbl = &point_methods;
		(*self)->points[index].of = *self;
	}
	(*self)->points[0].iid = which == CONNECTION_EVENTS ? &DIID_ConnectionEvents : &DIID_RecordsetEvents;
	(*self)->points[1].iid = which == CONNECTION_EVENTS ? &IID_ConnectionEventsVt : &IID_RecordsetEventsVt;
	return S_OK;
}

void sinks_end(struct sinks **self)
{
	if (!*self)
		return;
	while ((*self)->count) {
		IUnknown *const who = (*self)->listeners[--(*self)->count].who;
		IUnknown_Release(who);
	}
	release_memory((*self)->listeners);
	release_memory(*self);
	*self = NULL;
}

HRESULT sinks_point(struct sinks **self, IConnectionPointContainer *owner, int which, REFIID riid, IConnectionPoint **out)
{
	HRESULT status;
	int index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status = start(self, owner, which)))
		return status;
	for (index = 0; index < 2; ++index) {
		IID later = *(*self)->points[index].iid;
		/* Later versions number these from 0x1000 on. */
		later.Data1 |= 0x1000;
		if (IsEqualGUID(riid, (*self)->points[index].iid) || IsEqualGUID(riid, &later)) {
			*out = &(*self)->points[index].face;
			IConnectionPoint_AddRef(*out);
			return S_OK;
		}
	}
	return CONNECT_E_NOCONNECTION;
}

typedef struct {
	IEnumConnectionPoints face;
	LONG references;
	struct sinks *of;
	int next;
} points_walker;

static HRESULT WINAPI points_QueryInterface(IEnumConnectionPoints *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IEnumConnectionPoints) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumConnectionPoints_AddRef(face);
	return S_OK;
}

static ULONG WINAPI points_AddRef(IEnumConnectionPoints *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, points_walker, face)->references); }

static ULONG WINAPI points_Release(IEnumConnectionPoints *face)
{
	points_walker *const self = CONTAINING_RECORD(face, points_walker, face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		IConnectionPointContainer_Release(self->of->owner);
		release_memory(self);
	}
	return left;
}

static HRESULT WINAPI points_Next(IEnumConnectionPoints *face, ULONG count, IConnectionPoint **out, ULONG *given)
{
	points_walker *const self = CONTAINING_RECORD(face, points_walker, face);
	ULONG got = 0;
	if (!out)
		return E_POINTER;
	for (; got < count && self->next < 2; ++got) {
		out[got] = &self->of->points[self->next++].face;
		IConnectionPoint_AddRef(out[got]);
	}
	if (given)
		*given = got;
	return got == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI points_Skip(IEnumConnectionPoints *face, ULONG count)
{
	points_walker *const self = CONTAINING_RECORD(face, points_walker, face);
	const ULONG left = 2 - self->next;
	self->next += min(count, left);
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI points_Reset(IEnumConnectionPoints *face)
{
	CONTAINING_RECORD(face, points_walker, face)->next = 0;
	return S_OK;
}

static HRESULT WINAPI points_Clone(IEnumConnectionPoints *face, IEnumConnectionPoints **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static IEnumConnectionPointsVtbl points_methods = {points_QueryInterface, points_AddRef, points_Release, points_Next, points_Skip, points_Reset, points_Clone};

HRESULT sinks_points(struct sinks **self, IConnectionPointContainer *owner, int which, IEnumConnectionPoints **out)
{
	points_walker *made;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status = start(self, owner, which)))
		return status;
	if (!(made = allocate(sizeof *made)))
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &points_methods;
	made->references = 1;
	made->of = *self;
	IConnectionPointContainer_AddRef(owner);
	*out = &made->face;
	return S_OK;
}

/* telling */

enum { MOST_ARGUMENTS = 8, FIRST_OF_RECORDSETS = 9 };

/* The event's place in the table of functions, behind those of IUnknown. Commits stand before rollbacks there. */
static int table_place(DISPID event)
{
	return 3 + (event >= FIRST_OF_RECORDSETS ? event - FIRST_OF_RECORDSETS : event == 2 ? 3 : event == 3 ? 2 : event);
}

BOOL tell(struct sinks *self, DISPID event, VARIANT *arguments, int count)
{
	LONG *status = NULL;
	listener *all;
	int index, each, amount;
	if (!self || !(amount = self->count) || !(all = allocate(amount * sizeof *all)))
		return TRUE;
	for (each = 0; each < count; ++each)
		/* The status is the last number the listeners may change. */
		if (V_VT(arguments + each) == (VT_BYREF | VT_I4))
			status = V_I4REF(arguments + each);
	CopyMemory(all, self->listeners, amount * sizeof *all);
	for (index = 0; index < amount; ++index)
		IUnknown_AddRef(all[index].who);
	for (index = 0; index < amount; ++index) {
		VARIANT result;
		VariantInit(&result);
		if (all[index].direct) {
			VARTYPE types[MOST_ARGUMENTS];
			VARIANT *places[MOST_ARGUMENTS];
			for (each = 0; each < count; ++each) {
				types[each] = V_VT(arguments + each) == (VT_ARRAY | VT_VARIANT) ? VT_VARIANT : V_VT(arguments + each);
				places[each] = arguments + each;
			}
			DispCallFunc(all[index].who, table_place(event) * sizeof(void *), CC_STDCALL, VT_HRESULT, count, types, places, &result);
		} else {
			VARIANT turned[MOST_ARGUMENTS];
			DISPPARAMS parameters = {turned, NULL, count, 0};
			for (each = 0; each < count; ++each)
				turned[count - 1 - each] = arguments[each];
			IDispatch_Invoke((IDispatch *)all[index].who, event, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &parameters, &result, NULL, NULL);
		}
		VariantClear(&result);
		IUnknown_Release(all[index].who);
	}
	release_memory(all);
	return !status || *status != adStatusCancel;
}

static void put_object(VARIANT *into, void *what)
{
	V_VT(into) = VT_DISPATCH;
	V_DISPATCH(into) = what;
}

static void put_number(VARIANT *into, LONG number)
{
	V_VT(into) = VT_I4;
	V_I4(into) = number;
}

static void put_place(VARIANT *into, LONG *place)
{
	V_VT(into) = VT_BYREF | VT_I4;
	V_I4REF(into) = place;
}

BOOL connection_event(connection *self, DISPID event, LONG number, HRESULT status, object *command, recordset *rows)
{
	LONG state = FAILED(status) ? adStatusErrorsOccurred : adStatusOK;
	VARIANT arguments[MOST_ARGUMENTS];
	ADOError *problem = NULL;
	int count = 0;
	BOOL go_on;
	if (!self || !self->listeners || !self->listeners->count)
		return TRUE;
	/* Those that tell of a transaction or an execution begin with a number. */
	if (event == 1 || event == 5)
		put_number(arguments + count++, number);
	if (event != 8)
		put_object(arguments + count++, problem = FAILED(status) || !event ? first_error(self) : NULL);
	put_place(arguments + count++, &state);
	if (event == 5) {
		put_object(arguments + count++, command);
		put_object(arguments + count++, rows);
	}
	put_object(arguments + count++, self);
	go_on = tell(self->listeners, event, arguments, count);
	if (problem)
		object_drop(problem);
	return go_on;
}

static void put_text(VARIANT *into, BSTR *place)
{
	V_VT(into) = VT_BYREF | VT_BSTR;
	V_BSTRREF(into) = place;
}

BOOL will_connect(connection *self, BSTR *text, BSTR *user, BSTR *password)
{
	LONG state = adStatusOK, options = -1;
	VARIANT arguments[6];
	put_text(arguments, text);
	put_text(arguments + 1, user);
	put_text(arguments + 2, password);
	put_place(arguments + 3, &options);
	put_place(arguments + 4, &state);
	put_object(arguments + 5, self);
	return tell(self->listeners, 6, arguments, 6);
}

BOOL will_execute(connection *self, BSTR *text, LONG *options, object *command)
{
	LONG state = adStatusOK, cursor = adOpenUnspecified, lock = adLockUnspecified;
	VARIANT arguments[8];
	put_text(arguments, text);
	put_place(arguments + 1, &cursor);
	put_place(arguments + 2, &lock);
	put_place(arguments + 3, options);
	put_place(arguments + 4, &state);
	put_object(arguments + 5, command);
	put_object(arguments + 6, NULL);
	put_object(arguments + 7, self);
	return tell(self->listeners, 4, arguments, 8);
}

BOOL recordset_event(recordset *self, DISPID event, EventReasonEnum reason, LONG count, HRESULT status)
{
	const BOOL done = event == 12 || event == 14 || event == 16 || event == 19;
	LONG state = FAILED(status) ? adStatusErrorsOccurred : adStatusOK;
	VARIANT arguments[MOST_ARGUMENTS];
	VARIANT_BOOL more = VARIANT_FALSE;
	ADOError *problem = NULL;
	int used = 0;
	BOOL go_on;
	if (!self->listeners || !self->listeners->count)
		return TRUE;
	if (event == 17) {
		V_VT(arguments) = VT_BYREF | VT_BOOL;
		V_BOOLREF(arguments + used++) = &more;
	} else if (event != 19) {
		put_number(arguments + used++, reason);
	}
	if (event == 11 || event == 12)
		put_number(arguments + used++, count);
	if (done)
		put_object(arguments + used++, problem = FAILED(status) ? first_error(self->active) : NULL);
	put_place(arguments + used++, &state);
	put_object(arguments + used++, self);
	go_on = tell(self->listeners, event, arguments, used);
	if (problem)
		object_drop(problem);
	return go_on;
}
