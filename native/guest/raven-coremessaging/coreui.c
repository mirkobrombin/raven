/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* CoreUICreate, the core UI object of core messaging, as the frameworks of the Windows App SDK use it to open their visual
 * diagnostics port: they make a port object and a channel object through it, register a callback for clients that connect to the
 * port, and open the channel. The interfaces are private; what is here follows how those callers use them, and no client ever
 * connects, so the callback stays registered and is never called, as on a machine where no diagnostics tool is attached. */
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size))
#define FREE(block) HeapFree(GetProcessHeap(), 0, (block))

static const GUID iid_unknown = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
/* The private interfaces, by the identifiers their callers ask for. */
static const GUID iid_core_ui = {0x4b2edab9, 0x129b, 0x4733, {0xbe, 0x15, 0x35, 0x68, 0x53, 0xd5, 0x5a, 0xce}};
static const GUID iid_port = {0xfcd9d50d, 0x0902, 0x4a2d, {0xac, 0x94, 0xb9, 0x5c, 0x33, 0x16, 0xf6, 0xa0}};
static const GUID iid_channel = {0x37a94c05, 0x1aa6, 0x4cea, {0x90, 0x49, 0x08, 0x3b, 0xba, 0x05, 0x5c, 0xec}};

/* The methods past IUnknown that callers have no use for answer E_NOTIMPL; a table has room for all the ones they reach. */
#define METHODS 16

struct object {
	void **vtbl;
	LONG references;
	const GUID *iid;
	void *callback, *context;
};

static void *core_ui_table[METHODS], *port_table[METHODS], *channel_table[METHODS];

static HRESULT new_object(void **table, const GUID *iid, void **out)
{
	if (!out)
		return E_POINTER;
	struct object *self = ALLOC(sizeof *self);
	*out = self;
	if (!self)
		return E_OUTOFMEMORY;
	self->vtbl = table;
	self->references = 1;
	self->iid = iid;
	return S_OK;
}

static HRESULT WINAPI object_query(struct object *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (IsEqualGUID(iid, &iid_unknown) || IsEqualGUID(iid, self->iid)) {
		InterlockedIncrement(&self->references);
		*out = self;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI object_reference(struct object *self) { return InterlockedIncrement(&self->references); }

static ULONG WINAPI object_release(struct object *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left)
		FREE(self);
	return left;
}

static HRESULT WINAPI not_implemented(struct object *self) { return E_NOTIMPL; }

/* The core UI object makes the channel and the port. */
static HRESULT WINAPI core_ui_channel(struct object *self, void **out) { return new_object(channel_table, &iid_channel, out); }

static HRESULT WINAPI core_ui_port(struct object *self, void *name, void **out) { return new_object(port_table, &iid_port, out); }

/* A callback for the clients that connect to a port: kept with its context, and never called, as no client connects. */
static HRESULT WINAPI core_ui_listen(struct object *self, void *callback, void *context, struct object *port, void *registration)
{
	if (!callback || !port)
		return E_INVALIDARG;
	port->callback = callback;
	port->context = context;
	return S_OK;
}

/* Opening the channel succeeds; it carries nothing until a client is there. */
static HRESULT WINAPI channel_open(struct object *self, void *target, void *options, UINT32 flags) { return S_OK; }

static void fill(void **table)
{
	table[0] = object_query;
	table[1] = object_reference;
	table[2] = object_release;
	for (int index = 3; index < METHODS; index++)
		table[index] = not_implemented;
}

__declspec(dllexport) HRESULT WINAPI CoreUICreate(void **out)
{
	static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
	BOOL pending;
	if (InitOnceBeginInitialize(&once, 0, &pending, NULL) && pending) {
		fill(core_ui_table);
		fill(port_table);
		fill(channel_table);
		core_ui_table[3] = core_ui_channel;
		core_ui_table[8] = core_ui_port;
		core_ui_table[12] = core_ui_listen;
		channel_table[5] = channel_open;
		InitOnceComplete(&once, 0, NULL);
	}
	return new_object(core_ui_table, &iid_core_ui, out);
}
