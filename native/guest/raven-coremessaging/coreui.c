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
