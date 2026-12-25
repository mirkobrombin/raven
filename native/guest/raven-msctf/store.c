/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The text of a context whose program brought none: it is kept here, for input methods that need a place of their own to write. */
#include "document.h"

typedef struct {
	ITextStoreACP ITextStoreACP_iface;
	LONG references;
	ITextStoreACPSink *sink;
	WCHAR *text;
	LONG length, room, from, to;
	DWORD lock, waiting;
} store;

static void store_free(store *self)
{
	if (self->sink)
		CALL(self->sink, Release);
	FREE(self->text);
	FREE(self);
}

static const interface_place store_places[] = {{&IID_IUnknown, 0}, {&IID_ITextStoreACP, 0}};

UNKNOWN(store, store, ITextStoreACP_iface, ITextStoreACP)

static HRESULT WINAPI store_advise(ITextStoreACP *iface, REFIID riid, IUnknown *sink, DWORD mask)
{
	store *const self = (store *)iface;
	if (self->sink)
		return CONNECT_E_ADVISELIMIT;
	return CALL(sink, QueryInterface, &IID_ITextStoreACPSink, (void **)&self->sink);
}

static HRESULT WINAPI store_unadvise(ITextStoreACP *iface, IUnknown *sink)
{
	store *const self = (store *)iface;
	ITextStoreACPSink *const before = self->sink;
	self->sink = NULL;
	if (before)
		CALL(before, Release);
	return S_OK;
}

/* A lock asked for while there is one is given once that one ends. */
static HRESULT WINAPI store_lock(ITextStoreACP *iface, DWORD flags, HRESULT *session)
{
	store *const self = (store *)iface;
	if (!session)
		return E_INVALIDARG;
	*session = E_FAIL;
	if (!self->sink)
		return E_UNEXPECTED;
	if (self->lock) {
		*session = (flags & TS_LF_SYNC) ? TS_E_SYNCHRONOUS : TS_S_ASYNC;
		if (!(flags & TS_LF_SYNC))
			self->waiting |= flags;
		return S_OK;
	}
	CALL(iface, AddRef);
	self->lock = flags & TS_LF_READWRITE;
	*session = CALL(self->sink, OnLockGranted, self->lock);
	while (self->waiting && self->sink) {
		self->lock = self->waiting;
		self->waiting = 0;
		CALL(self->sink, OnLockGranted, self->lock);
	}
	self->lock = 0;
	CALL(iface, Release);
	return S_OK;
}

static HRESULT WINAPI store_status(ITextStoreACP *iface, TS_STATUS *out)
{
	*out = (TS_STATUS){0, TS_SS_NOHIDDENTEXT | TS_SS_TRANSITORY};
	return S_OK;
}

static HRESULT WINAPI store_query(ITextStoreACP *iface, LONG from, LONG to, ULONG count, LONG *out_from, LONG *out_to)
{
	const store *const self = (store *)iface;
	if (from < 0 || from > to || to > self->length)
		return E_INVALIDARG;
	*out_from = from;
	*out_to = to;
	return S_OK;
}
