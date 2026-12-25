/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A document that the text services can read and write, for the programs that test them. It writes down what matters of what it is asked; how
 * often its text is read does not. */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <objbase.h>
#include <olectl.h>
#include <msctf.h>
#include <textstor.h>

#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)
#define LENGTH(array) ((int)(sizeof (array) / sizeof *(array)))

static char lines[32768], *end = lines;
static BOOL silent;

static void note(const char *format, ...)
{
	va_list values;
	if (silent)
		return;
	va_start(values, format);
	end += wvsprintfA(end, format, values);
	va_end(values);
}

static void say(const char *text, int length)
{
	DWORD done;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, length, &done, NULL);
}

static ULONG WINAPI stay(void *self) { return 2; }

static WCHAR text[256] = L"The first line";
static LONG length = 14, selected_from = 4, selected_to = 9;
static DWORD lock;
static BOOL refuse;
static ITextStoreACPSink *services;
static DWORD services_mask;
static HWND window;

static HRESULT WINAPI store_query(ITextStoreACP *self, REFIID iid, void **out);

static HRESULT WINAPI store_advise(ITextStoreACP *self, REFIID iid, IUnknown *sink, DWORD mask)
{
	HRESULT result = E_NOINTERFACE;
	note(" advise(%x)", mask);
	services_mask = mask;
	if (!services)
		result = CALL(sink, QueryInterface, &IID_ITextStoreACPSink, (void **)&services);
	return result;
}

static HRESULT WINAPI store_unadvise(ITextStoreACP *self, IUnknown *sink)
{
	note(" unadvise");
	if (services)
		CALL(services, Release);
	services = NULL;
	return S_OK;
}

static HRESULT WINAPI store_lock(ITextStoreACP *self, DWORD wanted, HRESULT *session)
{
	note(" lock(%x)", wanted);
	if (refuse) {
		*session = TS_E_SYNCHRONOUS;
		return S_OK;
	}
	if (lock) {
		*session = TS_E_SYNCHRONOUS;
		return S_OK;
	}
	lock = wanted & ~TS_LF_SYNC;
	*session = CALL(services, OnLockGranted, lock);
	lock = 0;
	note(" unlock");
	return S_OK;
}

static HRESULT WINAPI store_status(ITextStoreACP *self, TS_STATUS *status)
{
	*status = (TS_STATUS){0, TS_SS_NOHIDDENTEXT};
	return S_OK;
}

static HRESULT WINAPI store_query_insert(ITextStoreACP *self, LONG from, LONG to, ULONG count, LONG *out_from, LONG *out_to)
{
	note(" may(%d,%d,%d)", from, to, count);
	*out_from = from;
	*out_to = to;
	return S_OK;
}

static HRESULT WINAPI store_selection(ITextStoreACP *self, ULONG index, ULONG count, TS_SELECTION_ACP *out, ULONG *fetched)
{
	*fetched = 0;
	if (!lock)
		return TS_E_NOLOCK;
	*out = (TS_SELECTION_ACP){selected_from, selected_to, {TS_AE_END, FALSE}};
	*fetched = 1;
	return S_OK;
}

static HRESULT WINAPI store_select(ITextStoreACP *self, ULONG count, const TS_SELECTION_ACP *given)
{
	note(" select(%d,%d,%d)", given->acpStart, given->acpEnd, given->style.ase);
	selected_from = given->acpStart;
	selected_to = given->acpEnd;
	return S_OK;
}

static HRESULT WINAPI store_text(ITextStoreACP *self, LONG from, LONG to, WCHAR *plain, ULONG room, ULONG *copied, TS_RUNINFO *runs, ULONG run_room, ULONG *run_count, LONG *next)
{
	if (!lock)
		return TS_E_NOLOCK;
	if (from < 0 || from > length || to > length)
		return TS_E_INVALIDPOS;
	if (to < 0)
		to = length;
	*copied = 0;
	*run_count = 0;
	for (; from < to && *copied < room; ++from)
		plain[(*copied)++] = text[from];
	if (run_room && *copied) {
		*runs = (TS_RUNINFO){*copied, TS_RT_PLAIN};
		*run_count = 1;
	}
	*next = from;
	return S_OK;
}

static void replace(LONG from, LONG to, const WCHAR *with, ULONG count, TS_TEXTCHANGE *change)
{
	const LONG after = length - to;
	for (LONG index = 0; index < after && (LONG)count <= to - from; ++index)
		text[from + count + index] = text[to + index];
	for (LONG index = after; index-- > 0 && (LONG)count > to - from;)
		text[from + count + index] = text[to + index];
	for (ULONG index = 0; index < count; ++index)
		text[from + index] = with[index];
	length = from + count + after;
	*change = (TS_TEXTCHANGE){from, to, from + count};
}

static HRESULT WINAPI store_set_text(ITextStoreACP *self, DWORD flags, LONG from, LONG to, const WCHAR *with, ULONG count, TS_TEXTCHANGE *change)
{
	note(" set(%x,%d,%d,%d)", flags, from, to, count);
	if (lock != TS_LF_READWRITE)
		return TS_E_NOLOCK;
	replace(from, to, with, count, change);
	return S_OK;
}

static HRESULT WINAPI store_none3(ITextStoreACP *self, LONG from, LONG to, IDataObject **out) { return E_NOTIMPL; }
static HRESULT WINAPI store_embedded(ITextStoreACP *self, LONG at, REFGUID service, REFIID iid, IUnknown **out) { return E_NOTIMPL; }
static HRESULT WINAPI store_query_embedded(ITextStoreACP *self, const GUID *service, const FORMATETC *format, BOOL *may) { *may = FALSE; return S_OK; }
static HRESULT WINAPI store_embed(ITextStoreACP *self, DWORD flags, LONG from, LONG to, IDataObject *object, TS_TEXTCHANGE *change) { return E_NOTIMPL; }

static HRESULT WINAPI store_insert(ITextStoreACP *self, DWORD flags, const WCHAR *with, ULONG count, LONG *from, LONG *to, TS_TEXTCHANGE *change)
{
	note(" insert(%x,%d)", flags, count);
	if (flags & TS_IAS_QUERYONLY) {
		*from = selected_from;
		*to = selected_to;
		return S_OK;
	}
	replace(selected_from, selected_to, with, count, change);
	if (from)
		*from = selected_from;
	if (to)
		*to = selected_from + count;
	selected_from = selected_to = selected_from + count;
	return S_OK;
}

static HRESULT WINAPI store_insert_object(ITextStoreACP *self, DWORD flags, IDataObject *object, LONG *from, LONG *to, TS_TEXTCHANGE *change) { return E_NOTIMPL; }

static HRESULT WINAPI store_attributes(ITextStoreACP *self, DWORD flags, ULONG count, const TS_ATTRID *names)
{
	return S_OK;
}

static HRESULT WINAPI store_attributes_at(ITextStoreACP *self, LONG at, ULONG count, const TS_ATTRID *names, DWORD flags)
{
	return S_OK;
}

static HRESULT WINAPI store_transition(ITextStoreACP *self, LONG from, LONG halt, ULONG count, const TS_ATTRID *names, DWORD flags, LONG *next, BOOL *found, LONG *offset)
{
	*next = halt;
	*found = FALSE;
	*offset = 0;
	return S_OK;
}

static HRESULT WINAPI store_retrieve(ITextStoreACP *self, ULONG count, TS_ATTRVAL *values, ULONG *fetched)
{
	*fetched = 0;
	return S_OK;
}

static HRESULT WINAPI store_end(ITextStoreACP *self, LONG *at) { *at = length; return S_OK; }
static HRESULT WINAPI store_view(ITextStoreACP *self, TsViewCookie *view) { *view = 7; return S_OK; }
static HRESULT WINAPI store_point(ITextStoreACP *self, TsViewCookie view, const POINT *point, DWORD flags, LONG *at) { *at = point->x / 10; return S_OK; }

static HRESULT WINAPI store_text_rectangle(ITextStoreACP *self, TsViewCookie view, LONG from, LONG to, RECT *out, BOOL *clipped)
{
	note(" rectangle(%d,%d,%d)", view, from, to);
	*out = (RECT){from * 10, 0, to * 10, 20};
	*clipped = FALSE;
	return S_OK;
}

static HRESULT WINAPI store_screen(ITextStoreACP *self, TsViewCookie view, RECT *out) { *out = (RECT){0, 0, 400, 20}; return S_OK; }
static HRESULT WINAPI store_window(ITextStoreACP *self, TsViewCookie view, HWND *out) { *out = window; return S_OK; }

static ITextStoreACPVtbl store_methods = {store_query, (void *)stay, (void *)stay, store_advise, store_unadvise, store_lock, store_status, store_query_insert,
	store_selection, store_select, store_text, store_set_text, store_none3, store_embedded, store_query_embedded, store_embed, store_insert,
	store_insert_object, store_attributes, store_attributes_at, store_attributes_at, store_transition, store_retrieve, store_end, store_view, store_point,
	store_text_rectangle, store_screen, store_window};
static ITextStoreACP store = {&store_methods};

/* The owner of the document hears of compositions. */
static HRESULT WINAPI owner_query(ITfContextOwnerCompositionSink *self, REFIID iid, void **out) { return store_query(&store, iid, out); }

static HRESULT WINAPI owner_start(ITfContextOwnerCompositionSink *self, ITfCompositionView *view, BOOL *fine)
{
	note(" composition begins");
	*fine = TRUE;
	return S_OK;
}

static HRESULT WINAPI owner_update(ITfContextOwnerCompositionSink *self, ITfCompositionView *view, ITfRange *range)
{
	LONG from = -1, count = -1;
	ITfRangeACP *place;
	if (range && CALL(range, QueryInterface, &IID_ITfRangeACP, (void **)&place) == S_OK) {
		CALL(place, GetExtent, &from, &count);
		CALL(place, Release);
	}
	note(" composition changes(%d+%d)", from, count);
	return S_OK;
}

static HRESULT WINAPI owner_end(ITfContextOwnerCompositionSink *self, ITfCompositionView *view)
{
	note(" composition ends");
	return S_OK;
}

static ITfContextOwnerCompositionSinkVtbl owner_methods = {owner_query, (void *)stay, (void *)stay, owner_start, owner_update, owner_end};
static ITfContextOwnerCompositionSink owner = {&owner_methods};

static HRESULT WINAPI store_query(ITextStoreACP *self, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_ITextStoreACP) ? (void *)&store :
		IsEqualIID(iid, &IID_ITfContextOwnerCompositionSink) ? (void *)&owner : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
