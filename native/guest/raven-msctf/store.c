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

static HRESULT WINAPI store_selection(ITextStoreACP *iface, ULONG index, ULONG count, TS_SELECTION_ACP *out, ULONG *fetched)
{
	const store *const self = (store *)iface;
	*fetched = 0;
	if (!count || (index && index != TS_DEFAULT_SELECTION))
		return index ? TS_E_NOSELECTION : S_OK;
	*out = (TS_SELECTION_ACP){self->from, self->to, {TS_AE_END, FALSE}};
	*fetched = 1;
	return S_OK;
}

static HRESULT WINAPI store_select(ITextStoreACP *iface, ULONG count, const TS_SELECTION_ACP *given)
{
	store *const self = (store *)iface;
	if (count != 1 || given->acpStart < 0 || given->acpStart > given->acpEnd || given->acpEnd > self->length)
		return E_INVALIDARG;
	self->from = given->acpStart;
	self->to = given->acpEnd;
	return S_OK;
}

static HRESULT WINAPI store_text(ITextStoreACP *iface, LONG from, LONG to, WCHAR *plain, ULONG room, ULONG *copied, TS_RUNINFO *runs, ULONG run_room,
	ULONG *run_count, LONG *next)
{
	const store *const self = (store *)iface;
	const LONG end = to < 0 ? self->length : to;
	*copied = *run_count = 0;
	*next = from;
	if (from < 0 || from > end || end > self->length)
		return TS_E_INVALIDPOS;
	const ULONG count = room ? min((ULONG)(end - from), room) : (ULONG)(end - from);
	if (room) {
		CopyMemory(plain, self->text + from, count * sizeof *plain);
		*copied = count;
	}
	if (run_room && count) {
		runs[0] = (TS_RUNINFO){count, TS_RT_PLAIN};
		*run_count = 1;
	}
	*next = from + count;
	return S_OK;
}

static HRESULT WINAPI store_set(ITextStoreACP *iface, DWORD flags, LONG from, LONG to, const WCHAR *text, ULONG count, TS_TEXTCHANGE *change)
{
	store *const self = (store *)iface;
	if (from < 0 || from > to || to > self->length)
		return TS_E_INVALIDPOS;
	const LONG length = self->length - (to - from) + count;
	if (length > self->room) {
		const LONG room = length + 256;
		WCHAR *const larger = self->text ? HeapReAlloc(GetProcessHeap(), 0, self->text, room * sizeof *larger) : ALLOC(room * sizeof *larger);
		if (!larger)
			return E_OUTOFMEMORY;
		self->text = larger;
		self->room = room;
	}
	MoveMemory(self->text + from + count, self->text + to, (self->length - to) * sizeof *self->text);
	CopyMemory(self->text + from, text, count * sizeof *text);
	self->length = length;
	self->from = self->to = from + count;
	*change = (TS_TEXTCHANGE){from, to, from + count};
	return S_OK;
}

static HRESULT WINAPI store_formatted(ITextStoreACP *iface, LONG from, LONG to, IDataObject **out) { return E_NOTIMPL; }
static HRESULT WINAPI store_embedded(ITextStoreACP *iface, LONG at, REFGUID service, REFIID riid, IUnknown **out) { return TS_E_NOOBJECT; }

static HRESULT WINAPI store_may_embed(ITextStoreACP *iface, const GUID *service, const FORMATETC *format, BOOL *fine)
{
	*fine = FALSE;
	return S_OK;
}

static HRESULT WINAPI store_embed(ITextStoreACP *iface, DWORD flags, LONG from, LONG to, IDataObject *object, TS_TEXTCHANGE *change) { return TS_E_FORMAT; }

static HRESULT WINAPI store_insert(ITextStoreACP *iface, DWORD flags, const WCHAR *text, ULONG count, LONG *from, LONG *to, TS_TEXTCHANGE *change)
{
	const store *const self = (store *)iface;
	const LONG start = self->from, end = self->to;
	HRESULT result = S_OK;
	if (!(flags & TS_IAS_QUERYONLY))
		result = store_set(iface, 0, start, end, text, count, change);
	if (SUCCEEDED(result) && !(flags & TS_IAS_NOQUERY) && from && to) {
		*from = start;
		*to = (flags & TS_IAS_QUERYONLY) ? end : start + (LONG)count;
	}
	return result;
}

static HRESULT WINAPI store_insert_object(ITextStoreACP *iface, DWORD flags, IDataObject *object, LONG *from, LONG *to, TS_TEXTCHANGE *change)
{
	return TS_E_FORMAT;
}

static HRESULT WINAPI store_attributes(ITextStoreACP *iface, DWORD flags, ULONG count, const TS_ATTRID *names) { return S_OK; }
static HRESULT WINAPI store_attributes_at(ITextStoreACP *iface, LONG at, ULONG count, const TS_ATTRID *names, DWORD flags) { return S_OK; }

static HRESULT WINAPI store_transition(ITextStoreACP *iface, LONG from, LONG halt, ULONG count, const TS_ATTRID *names, DWORD flags, LONG *next, BOOL *found, LONG *offset)
{
	*next = halt;
	*found = FALSE;
	*offset = 0;
	return S_OK;
}

static HRESULT WINAPI store_retrieve(ITextStoreACP *iface, ULONG count, TS_ATTRVAL *values, ULONG *fetched)
{
	*fetched = 0;
	return S_OK;
}

static HRESULT WINAPI store_end(ITextStoreACP *iface, LONG *out)
{
	*out = ((store *)iface)->length;
	return S_OK;
}

static HRESULT WINAPI store_view(ITextStoreACP *iface, TsViewCookie *out)
{
	*out = 0;
	return S_OK;
}

static HRESULT WINAPI store_point(ITextStoreACP *iface, TsViewCookie view, const POINT *point, DWORD flags, LONG *out) { return TS_E_NOLAYOUT; }
static HRESULT WINAPI store_area(ITextStoreACP *iface, TsViewCookie view, LONG from, LONG to, RECT *out, BOOL *clipped) { return TS_E_NOLAYOUT; }

static HRESULT WINAPI store_screen(ITextStoreACP *iface, TsViewCookie view, RECT *out)
{
	*out = (RECT){0};
	return S_OK;
}

static HRESULT WINAPI store_window(ITextStoreACP *iface, TsViewCookie view, HWND *out)
{
	*out = NULL;
	return S_OK;
}

HRESULT create_store(ITextStoreACP **out)
{
	static ITextStoreACPVtbl methods = {store_ITextStoreACP_iface_query, store_ITextStoreACP_iface_add, store_ITextStoreACP_iface_release, store_advise,
		store_unadvise, store_lock, store_status, store_query, store_selection, store_select, store_text, store_set, store_formatted, store_embedded,
		store_may_embed, store_embed, store_insert, store_insert_object, store_attributes, store_attributes_at, store_attributes_at, store_transition,
		store_retrieve, store_end, store_view, store_point, store_area, store_screen, store_window};
	store *const self = ALLOC(sizeof *self);
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	*self = (store){{&methods}, 1};
	InterlockedIncrement(&objects);
	*out = &self->ITextStoreACP_iface;
	return S_OK;
}
