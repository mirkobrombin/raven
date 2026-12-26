/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A context: the text of a program as input methods see it. They read and write it in sessions, for which the program gives a lock. */
#include "document.h"

static const GUID status_sink = {0x6b7d8d73, 0xb267, 0x4f69, {0xb3, 0x2e, 0x1c, 0xa3, 0x21, 0xce, 0x4f, 0x45}};
static const GUID layout_sink = {0x2af2d06a, 0xdd5b, 0x4927, {0xa0, 0xb4, 0x54, 0xf1, 0x9c, 0x91, 0xfa, 0xde}};
static const GUID transaction_sink = {0x708fbf70, 0xb520, 0x416b, {0xb0, 0x6c, 0x2c, 0x41, 0xab, 0x44, 0xf8, 0xba}};
static const GUID second_store = {0xf86ad89f, 0x5fe4, 0x4b8d, {0xbb, 0x9f, 0xef, 0x37, 0x97, 0xa8, 0x4f, 0x1f}};

/* Methods the headers lack; both interfaces begin alike and have one or two of them. */
typedef struct simple_sink simple_sink;

typedef struct {
	HRESULT (WINAPI *QueryInterface)(simple_sink *self, REFIID riid, void **out);
	ULONG (WINAPI *AddRef)(simple_sink *self);
	ULONG (WINAPI *Release)(simple_sink *self);
	union {
		HRESULT (WINAPI *OnStatusChange)(simple_sink *self, ITfContext *which, DWORD flags);
		HRESULT (WINAPI *OnLayoutChange)(simple_sink *self, ITfContext *which, DWORD code, ITfContextView *view);
		HRESULT (WINAPI *OnStartEditTransaction)(simple_sink *self, ITfContext *which);
	};
	HRESULT (WINAPI *OnEndEditTransaction)(simple_sink *self, ITfContext *which);
} simple_sink_methods;

struct simple_sink {
	const simple_sink_methods *lpVtbl;
};

struct session {
	session *next;
	TfClientId client;
	ITfEditSession *work;
	DWORD flags;
	HRESULT result;
	BOOL ran, awaited;              /* whoever asked looks at the result and frees it */
};

static void context_free(context *self)
{
	properties_free(self);
	compartments_free(&self->values);
	drop_listeners(&self->sinks);
	bridge_forget(self);
	if (self->composer)
		CALL(self->composer, Release);
	if (self->store)
		CALL(self->store, Release);
	FREE(self->changed);
	FREE(self);
}

static const interface_place context_places[] = {
	{&IID_IUnknown, offsetof(context, ITfContext_iface)},
	{&IID_ITfContext, offsetof(context, ITfContext_iface)},
	{&IID_ITfSource, offsetof(context, ITfSource_iface)},
	{&IID_ITfSourceSingle, offsetof(context, ITfSourceSingle_iface)},
	{&IID_ITfCompartmentMgr, offsetof(context, ITfCompartmentMgr_iface)},
	{&IID_ITfInsertAtSelection, offsetof(context, ITfInsertAtSelection_iface)},
	{&IID_ITfContextComposition, offsetof(context, ITfContextOwnerCompositionServices_iface)},
	{&IID_ITfContextOwnerCompositionServices, offsetof(context, ITfContextOwnerCompositionServices_iface)},
	{&IID_ITfContextOwnerServices, offsetof(context, ITfContextOwnerServices_iface)},
	{&IID_ITfMouseTracker, offsetof(context, ITfMouseTracker_iface)},
};

UNKNOWN(context, context, ITfContext_iface, ITfContext)
UNKNOWN(context, context, ITfSource_iface, ITfSource)
UNKNOWN(context, context, ITfSourceSingle_iface, ITfSourceSingle)
UNKNOWN(context, context, ITfCompartmentMgr_iface, ITfCompartmentMgr)
UNKNOWN(context, context, ITfInsertAtSelection_iface, ITfInsertAtSelection)
UNKNOWN(context, context, ITfContextOwnerCompositionServices_iface, ITfContextOwnerCompositionServices)
UNKNOWN(context, context, ITfContextOwnerServices_iface, ITfContextOwnerServices)
UNKNOWN(context, context, ITfMouseTracker_iface, ITfMouseTracker)

static context *self_of(ITfContext *iface) { return OWNER(context, ITfContext_iface, iface); }

BOOL may_read(const context *self, TfEditCookie cookie)
{
	return self->document && ((self->lock && cookie == self->cookie) || cookie == self->store_cookie);
}

BOOL may_write(const context *self, TfEditCookie cookie)
{
	return may_read(self, cookie) && (cookie == self->store_cookie || self->lock == TS_LF_READWRITE);
}

HRESULT context_end(context *self, LONG *out)
{
	HRESULT result = CALL(self->store, GetEndACP, out);
	if (result != E_NOTIMPL)
		return result;
	/* A program that does not know where its text ends still tells how far it can be read. */
	WCHAR text[128];
	TS_RUNINFO run[8];
	ULONG count, runs;
	LONG next;
	*out = 0;
	while (SUCCEEDED(result = CALL(self->store, GetText, *out, -1, text, COUNT(text), &count, run, COUNT(run), &runs, &next)) && next > *out)
		*out = next;
	return result;
}

/* ---- what changed ---- */

void context_changed(context *self, REFGUID name, LONG from, LONG to)
{
	changed_part *const place = grow((void **)&self->changed, &self->changed_count, &self->changed_room, sizeof *place);
	if (place)
		*place = (changed_part){*name, from, to};
}

void context_moved(context *self, const TS_TEXTCHANGE *change)
{
	const LONG by = change->acpNewEnd - change->acpOldEnd;
	ranges_moved(self, change);
	properties_moved(self, change);
	for (ULONG index = 0; index < self->changed_count; ++index) {
		changed_part *const one = &self->changed[index];
		if (one->from >= change->acpOldEnd)
			one->from += by;
		if (one->to >= change->acpOldEnd)
			one->to = max(one->to + by, one->from);
	}
	context_changed(self, &(GUID){0}, change->acpStart, change->acpNewEnd);
}

typedef struct {
	ITfEditRecord ITfEditRecord_iface;
	LONG references;
	context *owner;
	BOOL selection;
	ULONG count;
	changed_part parts[1];
} record;

static void record_free(record *self)
{
	CALL(&self->owner->ITfContext_iface, Release);
	FREE(self);
}

static const interface_place record_places[] = {{&IID_IUnknown, 0}, {&IID_ITfEditRecord, 0}};

UNKNOWN(record, record, ITfEditRecord_iface, ITfEditRecord)

static HRESULT WINAPI record_selection(ITfEditRecord *iface, BOOL *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = ((record *)iface)->selection;
	return S_OK;
}

static HRESULT WINAPI record_updates(ITfEditRecord *iface, DWORD flags, const GUID **names, ULONG count, IEnumTfRanges **out)
{
	const record *const self = (record *)iface;
	LONG from[64], to[64];
	range *made[64];
	ULONG found = 0, created = 0;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if ((flags & ~TF_GTP_INCL_TEXT) || (count && !names))
		return E_INVALIDARG;
	for (ULONG index = 0; index < self->count; ++index) {
		const changed_part *const part = &self->parts[index];
		BOOL wanted = (flags & TF_GTP_INCL_TEXT) && IsEqualGUID(&part->name, &(GUID){0});
		for (ULONG name = 0; name < count && !wanted; ++name)
			wanted = IsEqualGUID(&part->name, names[name]);
		if (!wanted)
			continue;
		LONG first = part->from, last = part->to;
		/* What touches is one part. */
		for (ULONG at = 0; at < found;)
			if (from[at] <= last && to[at] >= first) {
				first = min(first, from[at]);
				last = max(last, to[at]);
				--found;
				from[at] = from[found];
				to[at] = to[found];
				at = 0;
			} else {
				++at;
			}
		if (found == COUNT(from)) {
			first = min(first, from[--found]);
			last = max(last, to[found]);
		}
		from[found] = first;
		to[found++] = last;
	}
	HRESULT result = S_OK;
	for (; created < found && SUCCEEDED(result); created += SUCCEEDED(result))
		result = create_range(self->owner, from[created], to[created], &made[created]);
	if (SUCCEEDED(result))
		result = create_list(LIST_RANGES, made, created, (void **)out);
	for (ULONG index = 0; index < created; ++index)
		CALL(&made[index]->ITfRangeACP_iface, Release);
	return result;
}

/* Tells who listens to the edits what this one did. */
static void tell_edit(context *self)
{
	static ITfEditRecordVtbl methods = {record_ITfEditRecord_iface_query, record_ITfEditRecord_iface_add, record_ITfEditRecord_iface_release,
		record_selection, record_updates};
	if (!self->changed_count && !self->selection_changed)
		return;
	record *const made = ALLOC(sizeof *made + self->changed_count * sizeof *made->parts);
	if (made) {
		*made = (record){{&methods}, 1, self, self->selection_changed, self->changed_count};
		CopyMemory(made->parts, self->changed, self->changed_count * sizeof *made->parts);
		CALL(&self->ITfContext_iface, AddRef);
		InterlockedIncrement(&objects);
	}
	self->changed_count = 0;
	self->selection_changed = FALSE;
	if (!made)
		return;
	/* Whoever listens may read, and write only in a session of its own. */
	const DWORD lock = self->lock;
	const TfEditCookie cookie = self->cookie;
	self->lock = TS_LF_READ;
	self->cookie = next_cookie();
	FOR_LISTENERS(ITfTextEditSink, sink, &self->sinks, &IID_ITfTextEditSink)
		CALL(sink, OnEndEdit, &self->ITfContext_iface, self->cookie, &made->ITfEditRecord_iface);
	self->lock = lock;
	self->cookie = cookie;
	CALL(&made->ITfEditRecord_iface, Release);
}

/* ---- sessions ---- */

static BOOL covers(DWORD lock, DWORD flags) { return !(flags & TF_ES_READWRITE & ~lock); }

static void run_session(context *self, session *one)
{
	const TfEditCookie cookie = self->cookie;
	const TfClientId writer = self->writer;
	const DWORD lock = self->lock;
	self->lock = one->flags & TF_ES_READWRITE;
	self->cookie = next_cookie();
	self->writer = self->lock == TS_LF_READWRITE ? one->client : writer;
	one->ran = TRUE;
	one->result = CALL(one->work, DoEditSession, self->cookie);
	tell_edit(self);
	self->lock = lock;
	self->cookie = cookie;
	self->writer = writer;
}

static void free_session(session *one)
{
	CALL(one->work, Release);
	FREE(one);
}

static void remove_session(context *self, session *one)
{
	session **place = &self->sessions;
	while (*place && *place != one)
		place = &(*place)->next;
	if (*place)
		*place = one->next;
}

static HRESULT WINAPI context_session(ITfContext *iface, TfClientId client, ITfEditSession *work, DWORD flags, HRESULT *out)
{
	context *const self = self_of(iface);
	TS_STATUS status = {0, 0};
	HRESULT granted = E_FAIL;
	if (!out)
		return E_INVALIDARG;
	*out = E_FAIL;
	if (!work || !(flags & TF_ES_READ) || (flags & (TF_ES_SYNC | TF_ES_ASYNC)) == (TF_ES_SYNC | TF_ES_ASYNC))
		return E_INVALIDARG;
	if (!self->document)
		return TF_E_DISCONNECTED;
	const BOOL inside = self->lock && covers(self->lock, flags);
	if (self->lock && !inside && (flags & TF_ES_SYNC)) {
		*out = TF_E_SYNCHRONOUS;
		return S_OK;
	}
	if ((flags & TF_ES_READWRITE) == TF_ES_READWRITE && SUCCEEDED(CALL(self->store, GetStatus, &status)) && (status.dwDynamicFlags & TS_SD_READONLY)) {
		*out = TS_E_READONLY;
		return S_OK;
	}
	session *const own = ALLOC(sizeof *own);
	if (!own)
		return E_OUTOFMEMORY;
	*own = (session){NULL, client, work, flags, E_FAIL};
	CALL(work, AddRef);
	CALL(iface, AddRef);
	if (inside && !(flags & TF_ES_ASYNC)) {
		run_session(self, own);
		*out = own->result;
		free_session(own);
		CALL(iface, Release);
		return S_OK;
	}
	session **place = &self->sessions;
	while (*place)
		place = &(*place)->next;
	*place = own;
	if (flags & TF_ES_ASYNC) {
		*out = TF_S_ASYNC;
		manager_later(document_manager(self->document), self);
		CALL(iface, Release);
		return S_OK;
	}
	own->awaited = TRUE;
	const HRESULT result = CALL(self->store, RequestLock, (flags & TF_ES_READWRITE) | (flags & TF_ES_SYNC ? TS_LF_SYNC : 0), &granted);
	const BOOL done = own->ran || (flags & TF_ES_SYNC) || FAILED(result) || FAILED(granted);
	*out = FAILED(result) || !own->ran || !(flags & TF_ES_SYNC) ? granted : own->result;
	if (done) {
		remove_session(self, own);
		free_session(own);
	} else {
		own->awaited = FALSE;
	}
	CALL(iface, Release);
	return result;
}

/* Asks for the lock that what waits needs. */
void context_later(context *self)
{
	DWORD wanted = 0;
	HRESULT granted;
	for (const session *one = self->sessions; one; one = one->next)
		if (!one->awaited)
			wanted |= one->flags & TF_ES_READWRITE;
	if (wanted && self->document)
		CALL(self->store, RequestLock, wanted, &granted);
}

static HRESULT WINAPI context_writing(ITfContext *iface, TfClientId client, BOOL *out)
{
	const context *const self = self_of(iface);
	if (!out)
		return E_INVALIDARG;
	*out = self->lock == TS_LF_READWRITE && self->writer == client;
	return S_OK;
}

/* ---- what the program tells ---- */

static context *of_sink(ITextStoreACPSink *iface) { return OWNER(context, ITextStoreACPSink_iface, iface); }

static HRESULT WINAPI sink_query(ITextStoreACPSink *iface, REFIID riid, void **out)
{
	static const interface_place places[] = {
		{&IID_IUnknown, offsetof(context, ITextStoreACPSink_iface)},
		{&IID_ITextStoreACPSink, offsetof(context, ITextStoreACPSink_iface)},
		{&IID_ITextStoreACPServices, offsetof(context, ITextStoreACPServices_iface)},
	};
	return find_interface(of_sink(iface), places, COUNT(places), riid, out);
}

static ULONG WINAPI sink_add(ITextStoreACPSink *iface) { return CALL(&of_sink(iface)->ITfContext_iface, AddRef); }
static ULONG WINAPI sink_release(ITextStoreACPSink *iface) { return CALL(&of_sink(iface)->ITfContext_iface, Release); }

/* Changes the program made are told once it gives a lock, unless it is in a session already. */
static HRESULT tell_later(context *self)
{
	HRESULT granted;
	if (!self->lock && self->document)
		CALL(self->store, RequestLock, TS_LF_READ, &granted);
	return S_OK;
}

static HRESULT WINAPI sink_text(ITextStoreACPSink *iface, DWORD flags, const TS_TEXTCHANGE *change)
{
	context *const self = of_sink(iface);
	if (!change || change->acpStart < 0 || change->acpOldEnd < change->acpStart || change->acpNewEnd < change->acpStart)
		return E_INVALIDARG;
	context_moved(self, change);
	return tell_later(self);
}

static HRESULT WINAPI sink_selection(ITextStoreACPSink *iface)
{
	context *const self = of_sink(iface);
	self->selection_changed = TRUE;
	return tell_later(self);
}

static HRESULT get_view(context *self, ITfContextView **out);

static HRESULT WINAPI sink_layout(ITextStoreACPSink *iface, TsLayoutCode code, TsViewCookie cookie)
{
	context *const self = of_sink(iface);
	ITfContextView *view;
	if (FAILED(get_view(self, &view)))
		return S_OK;
	FOR_LISTENERS(simple_sink, sink, &self->sinks, &layout_sink)
		CALL(sink, OnLayoutChange, &self->ITfContext_iface, code, view);
	CALL(view, Release);
	return S_OK;
}

static HRESULT WINAPI sink_status(ITextStoreACPSink *iface, DWORD flags)
{
	context *const self = of_sink(iface);
	FOR_LISTENERS(simple_sink, sink, &self->sinks, &status_sink)
		CALL(sink, OnStatusChange, &self->ITfContext_iface, flags);
	return S_OK;
}

static HRESULT WINAPI sink_attributes(ITextStoreACPSink *iface, LONG from, LONG to, ULONG count, const TS_ATTRID *names)
{
	context *const self = of_sink(iface);
	if (count && !names)
		return E_INVALIDARG;
	for (ULONG index = 0; index < count; ++index)
		context_changed(self, &names[index], from, to);
	return tell_later(self);
}

static HRESULT WINAPI sink_locked(ITextStoreACPSink *iface, DWORD lock)
{
	context *const self = of_sink(iface);
	if (!(lock & TS_LF_READ))
		return E_INVALIDARG;
	if (self->lock)
		return E_UNEXPECTED;
	CALL(iface, AddRef);
	self->lock = lock & TS_LF_READWRITE;
	self->cookie = next_cookie();
	/* What the program changed before comes first, so that each session is told by itself. */
	tell_edit(self);
	for (;;) {
		session *one = self->sessions;
		while (one && !covers(self->lock, one->flags))
			one = one->next;
		if (!one)
			break;
		remove_session(self, one);
		run_session(self, one);
		if (!one->awaited)
			free_session(one);
	}
	self->lock = 0;
	self->cookie = 0;
	CALL(iface, Release);
	return S_OK;
}

static HRESULT WINAPI sink_begin(ITextStoreACPSink *iface)
{
	context *const self = of_sink(iface);
	FOR_LISTENERS(simple_sink, sink, &self->sinks, &transaction_sink)
		CALL(sink, OnStartEditTransaction, &self->ITfContext_iface);
	return S_OK;
}

static HRESULT WINAPI sink_end(ITextStoreACPSink *iface)
{
	context *const self = of_sink(iface);
	FOR_LISTENERS(simple_sink, sink, &self->sinks, &transaction_sink)
		CALL(sink, OnEndEditTransaction, &self->ITfContext_iface);
	return S_OK;
}

static ITextStoreACPSinkVtbl sink_methods = {sink_query, sink_add, sink_release, sink_text, sink_selection, sink_layout, sink_status, sink_attributes,
	sink_locked, sink_begin, sink_end};

static context *of_services(ITextStoreACPServices *iface) { return OWNER(context, ITextStoreACPServices_iface, iface); }

static HRESULT WINAPI services_query(ITextStoreACPServices *iface, REFIID riid, void **out)
{
	return sink_query(&of_services(iface)->ITextStoreACPSink_iface, riid, out);
}

static ULONG WINAPI services_add(ITextStoreACPServices *iface) { return CALL(&of_services(iface)->ITfContext_iface, AddRef); }
static ULONG WINAPI services_release(ITextStoreACPServices *iface) { return CALL(&of_services(iface)->ITfContext_iface, Release); }

/* Values are kept with the text only while the program runs. */
static HRESULT WINAPI services_save(ITextStoreACPServices *iface, ITfProperty *property, ITfRange *part, TF_PERSISTENT_PROPERTY_HEADER_ACP *header, IStream *stream)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI services_load(ITextStoreACPServices *iface, ITfProperty *property, const TF_PERSISTENT_PROPERTY_HEADER_ACP *header, IStream *stream,
	ITfPersistentPropertyLoaderACP *loader)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI services_load_now(ITextStoreACPServices *iface, ITfProperty *property) { return S_OK; }

static HRESULT make_range(context *self, LONG from, LONG to, ITfRangeACP **out)
{
	range *made;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (from < 0 || to < from)
		return E_INVALIDARG;
	const HRESULT result = create_range(self, from, to, &made);
	if (SUCCEEDED(result))
		*out = &made->ITfRangeACP_iface;
	return result;
}

static HRESULT WINAPI services_range(ITextStoreACPServices *iface, LONG from, LONG to, ITfRangeACP **out) { return make_range(of_services(iface), from, to, out); }

static ITextStoreACPServicesVtbl services_methods = {services_query, services_add, services_release, services_save, services_load, services_load_now, services_range};

/* ---- the selection and the ends of the text ---- */

static HRESULT WINAPI context_selection(ITfContext *iface, TfEditCookie cookie, ULONG index, ULONG count, TF_SELECTION *out, ULONG *fetched)
{
	context *const self = self_of(iface);
	HRESULT result = S_OK;
	if (!out || !fetched)
		return E_INVALIDARG;
	*fetched = 0;
	if (!may_read(self, cookie))
		return TF_E_NOLOCK;
	const ULONG first = index == TF_DEFAULT_SELECTION ? 0 : index;
	for (ULONG at = 0; at < count && SUCCEEDED(result); ++at) {
		TS_SELECTION_ACP one;
		ULONG found = 0;
		range *made;
		result = CALL(self->store, GetSelection, index == TF_DEFAULT_SELECTION ? TS_DEFAULT_SELECTION : first + at, 1, &one, &found);
		if (FAILED(result) || !found)
			break;
		result = create_range(self, one.acpStart, one.acpEnd, &made);
		if (FAILED(result))
			break;
		out[at] = (TF_SELECTION){(ITfRange *)&made->ITfRangeACP_iface, {(TfActiveSelEnd)one.style.ase, one.style.fInterimChar}};
		++*fetched;
		if (index == TF_DEFAULT_SELECTION)
			break;
	}
	return *fetched && result == TS_E_NOSELECTION ? S_OK : result;
}

static HRESULT WINAPI context_select(ITfContext *iface, TfEditCookie cookie, ULONG count, const TF_SELECTION *given)
{
	context *const self = self_of(iface);
	if (!count || !given)
		return E_INVALIDARG;
	if (!may_write(self, cookie))
		return TF_E_NOLOCK;
	TS_SELECTION_ACP *const all = ALLOC(count * sizeof *all);
	HRESULT result = all ? S_OK : E_OUTOFMEMORY;
	for (ULONG index = 0; index < count && SUCCEEDED(result); ++index) {
		const range *const part = range_of(self, given[index].range);
		if (part)
			all[index] = (TS_SELECTION_ACP){part->from, part->to, {(TsActiveSelEnd)given[index].style.ase, given[index].style.fInterimChar}};
		else
			result = E_INVALIDARG;
	}
	if (SUCCEEDED(result))
		result = CALL(self->store, SetSelection, count, all);
	if (SUCCEEDED(result))
		self->selection_changed = TRUE;
	FREE(all);
	return result;
}

static HRESULT edge(context *self, TfEditCookie cookie, BOOL end, ITfRange **out)
{
	LONG at = 0;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!may_read(self, cookie))
		return TF_E_NOLOCK;
	const HRESULT result = end ? context_end(self, &at) : S_OK;
	return FAILED(result) ? result : make_range(self, at, at, (ITfRangeACP **)out);
}

static HRESULT WINAPI context_start(ITfContext *iface, TfEditCookie cookie, ITfRange **out) { return edge(self_of(iface), cookie, FALSE, out); }
static HRESULT WINAPI context_last(ITfContext *iface, TfEditCookie cookie, ITfRange **out) { return edge(self_of(iface), cookie, TRUE, out); }

/* ---- where the text is seen ---- */

typedef struct {
	ITfContextView ITfContextView_iface;
	LONG references;
	context *owner;
	TsViewCookie cookie;
} view;

static void view_free(view *self)
{
	CALL(&self->owner->ITfContext_iface, Release);
	FREE(self);
}

static const interface_place view_places[] = {{&IID_IUnknown, 0}, {&IID_ITfContextView, 0}};

UNKNOWN(view, view, ITfContextView_iface, ITfContextView)

static HRESULT WINAPI view_from_point(ITfContextView *iface, TfEditCookie cookie, const POINT *point, DWORD flags, ITfRange **out)
{
	const view *const self = (view *)iface;
	LONG at;
	if (!point || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	const HRESULT result = CALL(self->owner->store, GetACPFromPoint, self->cookie, point, flags, &at);
	return FAILED(result) ? result : make_range(self->owner, at, at, (ITfRangeACP **)out);
}

static HRESULT WINAPI view_area(ITfContextView *iface, TfEditCookie cookie, ITfRange *part, RECT *out, BOOL *clipped)
{
	const view *const self = (view *)iface;
	const range *const place = range_of(self->owner, part);
	if (!place || !out || !clipped)
		return E_INVALIDARG;
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	return CALL(self->owner->store, GetTextExt, self->cookie, place->from, place->to, out, clipped);
}

static HRESULT WINAPI view_screen(ITfContextView *iface, RECT *out)
{
	const view *const self = (view *)iface;
	if (!out)
		return E_INVALIDARG;
	return CALL(self->owner->store, GetScreenExt, self->cookie, out);
}

static HRESULT WINAPI view_window(ITfContextView *iface, HWND *out)
{
	const view *const self = (view *)iface;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return self->owner->second_store ? E_NOTIMPL : CALL(self->owner->store, GetWnd, self->cookie, out);
}

static HRESULT get_view(context *self, ITfContextView **out)
{
	static ITfContextViewVtbl methods = {view_ITfContextView_iface_query, view_ITfContextView_iface_add, view_ITfContextView_iface_release,
		view_from_point, view_area, view_screen, view_window};
	TsViewCookie cookie;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!self->document)
		return TF_E_DISCONNECTED;
	const HRESULT result = CALL(self->store, GetActiveView, &cookie);
	if (FAILED(result))
		return result;
	view *const made = ALLOC(sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	*made = (view){{&methods}, 1, self, cookie};
	CALL(&self->ITfContext_iface, AddRef);
	InterlockedIncrement(&objects);
	*out = &made->ITfContextView_iface;
	return S_OK;
}

static HRESULT WINAPI context_view(ITfContext *iface, ITfContextView **out) { return get_view(self_of(iface), out); }

static HRESULT WINAPI context_views(ITfContext *iface, IEnumTfContextViews **out)
{
	ITfContextView *only;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	HRESULT result = get_view(self_of(iface), &only);
	if (FAILED(result))
		return result;
	result = create_list(LIST_VIEWS, &only, 1, (void **)out);
	CALL(only, Release);
	return result;
}

/* ---- the rest of the context ---- */

static HRESULT WINAPI context_status(ITfContext *iface, TF_STATUS *out)
{
	context *const self = self_of(iface);
	if (!out)
		return E_INVALIDARG;
	*out = (TF_STATUS){0};
	return self->document ? CALL(self->store, GetStatus, out) : TF_E_DISCONNECTED;
}

static HRESULT WINAPI context_property(ITfContext *iface, REFGUID name, ITfProperty **out) { return get_property(self_of(iface), name, out); }
static HRESULT WINAPI context_app_property(ITfContext *iface, REFGUID name, ITfReadOnlyProperty **out) { return get_app_property(self_of(iface), name, out); }

static HRESULT WINAPI context_track(ITfContext *iface, const GUID **names, ULONG count, const GUID **app_names, ULONG app_count, ITfReadOnlyProperty **out)
{
	return track_properties(self_of(iface), names, count, app_names, app_count, out);
}

static HRESULT WINAPI context_properties(ITfContext *iface, IEnumTfProperties **out) { return list_properties(self_of(iface), out); }

static HRESULT WINAPI context_document(ITfContext *iface, ITfDocumentMgr **out)
{
	const context *const self = self_of(iface);
	if (!out)
		return E_INVALIDARG;
	*out = self->document ? document_interface(self->document) : NULL;
	if (!*out)
		return S_FALSE;
	CALL(*out, AddRef);
	return S_OK;
}

static HRESULT WINAPI context_backup(ITfContext *iface, TfEditCookie cookie, ITfRange *part, ITfRangeBackup **out);

static ITfContextVtbl context_methods = {context_ITfContext_iface_query, context_ITfContext_iface_add, context_ITfContext_iface_release, context_session,
	context_writing, context_selection, context_select, context_start, context_last, context_view, context_views, context_status, context_property,
	context_app_property, context_track, context_properties, context_document, context_backup};

context *context_of(ITfContext *iface) { return iface && iface->lpVtbl == &context_methods ? self_of(iface) : NULL; }

/* ---- the text of a part, to be put back later ---- */

typedef struct {
	ITfRangeBackup ITfRangeBackup_iface;
	LONG references;
	context *owner;
	ULONG count;
	WCHAR text[1];
} backup;

static void backup_free(backup *self)
{
	CALL(&self->owner->ITfContext_iface, Release);
	FREE(self);
}

static const interface_place backup_places[] = {{&IID_IUnknown, 0}, {&IID_ITfRangeBackup, 0}};

UNKNOWN(backup, backup, ITfRangeBackup_iface, ITfRangeBackup)

static HRESULT WINAPI backup_restore(ITfRangeBackup *iface, TfEditCookie cookie, ITfRange *part)
{
	const backup *const self = (backup *)iface;
	range *const place = range_of(self->owner, part);
	return place ? CALL(&place->ITfRangeACP_iface, SetText, cookie, 0, self->text, self->count) : E_INVALIDARG;
}

static HRESULT WINAPI context_backup(ITfContext *iface, TfEditCookie cookie, ITfRange *part, ITfRangeBackup **out)
{
	static ITfRangeBackupVtbl methods = {backup_ITfRangeBackup_iface_query, backup_ITfRangeBackup_iface_add, backup_ITfRangeBackup_iface_release, backup_restore};
	context *const self = self_of(iface);
	range *const place = range_of(self, part);
	if (!place || !out)
		return E_INVALIDARG;
	*out = NULL;
	const ULONG room = place->to - place->from;
	backup *const made = ALLOC(sizeof *made + room * sizeof *made->text);
	if (!made)
		return E_OUTOFMEMORY;
	*made = (backup){{&methods}, 1, self};
	const HRESULT result = CALL(&place->ITfRangeACP_iface, GetText, cookie, 0, made->text, room, &made->count);
	if (FAILED(result)) {
		FREE(made);
		return result;
	}
	CALL(iface, AddRef);
	InterlockedIncrement(&objects);
	*out = &made->ITfRangeBackup_iface;
	return S_OK;
}

/* ---- text at the selection ---- */

static HRESULT inserted(context *self, HRESULT result, DWORD flags, LONG from, LONG to, const TS_TEXTCHANGE *change, ITfRange **out)
{
	const BOOL query = (flags & TF_IAS_QUERYONLY) != 0;
	range *made = NULL;
	composition *around = NULL;
	if (FAILED(result))
		return result;
	if (!query) {
		context_moved(self, change);
		self->selection_changed = TRUE;
		from = change->acpStart;
		to = change->acpNewEnd;
	}
	result = create_range(self, from, to, &made);
	if (FAILED(result))
		return result;
	if (!query && !(flags & TF_IAS_NO_DEFAULT_COMPOSITION) && !composition_around(self, from, to) &&
		SUCCEEDED(start_composition(self, made, NULL, &around)) && around) {
		end_composition(around);
		CALL(&around->ITfComposition_iface, Release);
	}
	if (out && !(flags & TF_IAS_NOQUERY))
		*out = (ITfRange *)&made->ITfRangeACP_iface;
	else
		CALL(&made->ITfRangeACP_iface, Release);
	return S_OK;
}

static HRESULT WINAPI insert_text(ITfInsertAtSelection *iface, TfEditCookie cookie, DWORD flags, const WCHAR *text, LONG length, ITfRange **out)
{
	context *const self = OWNER(context, ITfInsertAtSelection_iface, iface);
	LONG from = 0, to = 0;
	TS_TEXTCHANGE change = {0};
	if (out)
		*out = NULL;
	if ((!out && !(flags & TF_IAS_NOQUERY)) || (!text && length && !(flags & TF_IAS_QUERYONLY)) ||
		(flags & (TF_IAS_NOQUERY | TF_IAS_QUERYONLY)) == (TF_IAS_NOQUERY | TF_IAS_QUERYONLY))
		return E_INVALIDARG;
	if (!(flags & TF_IAS_QUERYONLY ? may_read(self, cookie) : may_write(self, cookie)))
		return TF_E_NOLOCK;
	if (length < 0)
		length = text ? lstrlenW(text) : 0;
	const HRESULT result = CALL(self->store, InsertTextAtSelection, flags & (TS_IAS_NOQUERY | TS_IAS_QUERYONLY), text ? text : L"", length, &from, &to, &change);
	return inserted(self, result, flags, from, to, &change, out);
}

static HRESULT WINAPI insert_object(ITfInsertAtSelection *iface, TfEditCookie cookie, DWORD flags, IDataObject *object, ITfRange **out)
{
	context *const self = OWNER(context, ITfInsertAtSelection_iface, iface);
	LONG from = 0, to = 0;
	TS_TEXTCHANGE change = {0};
	if (out)
		*out = NULL;
	if (!object || (!out && !(flags & TF_IAS_NOQUERY)))
		return E_INVALIDARG;
	if (!(flags & TF_IAS_QUERYONLY ? may_read(self, cookie) : may_write(self, cookie)))
		return TF_E_NOLOCK;
	const HRESULT result = CALL(self->store, InsertEmbeddedAtSelection, flags & (TS_IAS_NOQUERY | TS_IAS_QUERYONLY), object, &from, &to, &change);
	return inserted(self, result, flags, from, to, &change, out);
}

static ITfInsertAtSelectionVtbl insert_methods = {context_ITfInsertAtSelection_iface_query, context_ITfInsertAtSelection_iface_add,
	context_ITfInsertAtSelection_iface_release, insert_text, insert_object};

/* ---- compositions ---- */

static context *of_compositions(ITfContextOwnerCompositionServices *iface) { return OWNER(context, ITfContextOwnerCompositionServices_iface, iface); }

static HRESULT WINAPI compositions_start(ITfContextOwnerCompositionServices *iface, TfEditCookie cookie, ITfRange *part, ITfCompositionSink *sink, ITfComposition **out)
{
	context *const self = of_compositions(iface);
	range *const place = range_of(self, part);
	composition *made;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!place)
		return E_INVALIDARG;
	if (!may_write(self, cookie))
		return TF_E_NOLOCK;
	const HRESULT result = start_composition(self, place, sink, &made);
	if (SUCCEEDED(result) && made)
		*out = &made->ITfComposition_iface;
	return result;
}

static HRESULT WINAPI compositions_list(ITfContextOwnerCompositionServices *iface, IEnumITfCompositionView **out)
{
	return list_compositions(of_compositions(iface), NULL, out);
}

static HRESULT WINAPI compositions_find(ITfContextOwnerCompositionServices *iface, TfEditCookie cookie, ITfRange *part, IEnumITfCompositionView **out)
{
	context *const self = of_compositions(iface);
	const range *const place = range_of(self, part);
	if (!out || (part && !place))
		return E_INVALIDARG;
	*out = NULL;
	return may_read(self, cookie) ? list_compositions(self, place, out) : TF_E_NOLOCK;
}

static HRESULT WINAPI compositions_take(ITfContextOwnerCompositionServices *iface, TfEditCookie cookie, ITfCompositionView *which, ITfCompositionSink *sink, ITfComposition **out)
{
	context *const self = of_compositions(iface);
	composition *const found = which ? composition_of(self, which) : NULL;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!found)
		return E_INVALIDARG;
	if (!may_write(self, cookie))
		return TF_E_NOLOCK;
	ITfCompositionSink *const before = found->sink;
	if (before) {
		CALL(before, OnCompositionTerminated, cookie, &found->ITfComposition_iface);
		CALL(before, Release);
	}
	if (sink)
		CALL(sink, AddRef);
	found->sink = sink;
	*out = &found->ITfComposition_iface;
	CALL(*out, AddRef);
	return S_OK;
}

typedef struct {
	ITfEditSession ITfEditSession_iface;
	LONG references;
	context *owner;
	composition *only;
} ending;

static void ending_free(ending *self)
{
	if (self->only)
		CALL(&self->only->ITfComposition_iface, Release);
	CALL(&self->owner->ITfContext_iface, Release);
	FREE(self);
}

static const interface_place ending_places[] = {{&IID_IUnknown, 0}, {&IID_ITfEditSession, 0}};

UNKNOWN(ending, ending, ITfEditSession_iface, ITfEditSession)

static HRESULT WINAPI ending_run(ITfEditSession *iface, TfEditCookie cookie)
{
	ending *const self = (ending *)iface;
	if (self->only)
		terminate_composition(self->only, cookie);
	while (!self->only && self->owner->compositions)
		terminate_composition(self->owner->compositions, cookie);
	return S_OK;
}

/* The program ends one composition, or all of them. */
static HRESULT WINAPI compositions_terminate(ITfContextOwnerCompositionServices *iface, ITfCompositionView *which)
{
	static ITfEditSessionVtbl methods = {ending_ITfEditSession_iface_query, ending_ITfEditSession_iface_add, ending_ITfEditSession_iface_release, ending_run};
	context *const self = of_compositions(iface);
	composition *const found = which ? composition_of(self, which) : NULL;
	HRESULT done;
	if (which && !found)
		return E_INVALIDARG;
	if (!self->compositions)
		return S_OK;
	ending *const work = ALLOC(sizeof *work);
	if (!work)
		return E_OUTOFMEMORY;
	*work = (ending){{&methods}, 1, self, found};
	CALL(&self->ITfContext_iface, AddRef);
	if (found)
		CALL(&found->ITfComposition_iface, AddRef);
	InterlockedIncrement(&objects);
	HRESULT result = CALL(&self->ITfContext_iface, RequestEditSession, 0, &work->ITfEditSession_iface, TF_ES_SYNC | TF_ES_READWRITE, &done);
	/* A program that cannot do it now does it once it is done with what it does. */
	if (SUCCEEDED(result) && done == TF_E_SYNCHRONOUS)
		result = CALL(&self->ITfContext_iface, RequestEditSession, 0, &work->ITfEditSession_iface, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &done);
	CALL(&work->ITfEditSession_iface, Release);
	return FAILED(result) ? result : done;
}

static ITfContextOwnerCompositionServicesVtbl composition_methods = {context_ITfContextOwnerCompositionServices_iface_query,
	context_ITfContextOwnerCompositionServices_iface_add, context_ITfContextOwnerCompositionServices_iface_release, compositions_start, compositions_list,
	compositions_find, compositions_take, compositions_terminate};

/* ---- its owner's services ---- */

static context *of_owner(ITfContextOwnerServices *iface) { return OWNER(context, ITfContextOwnerServices_iface, iface); }

static HRESULT WINAPI owner_layout(ITfContextOwnerServices *iface) { return sink_layout(&of_owner(iface)->ITextStoreACPSink_iface, TS_LC_CHANGE, 0); }

static HRESULT WINAPI owner_status(ITfContextOwnerServices *iface, DWORD flags) { return sink_status(&of_owner(iface)->ITextStoreACPSink_iface, flags); }

static HRESULT WINAPI owner_attribute(ITfContextOwnerServices *iface, REFGUID name)
{
	return name ? sink_attributes(&of_owner(iface)->ITextStoreACPSink_iface, 0, MAXLONG, 1, name) : E_INVALIDARG;
}

static HRESULT WINAPI owner_save(ITfContextOwnerServices *iface, ITfProperty *property, ITfRange *part, TF_PERSISTENT_PROPERTY_HEADER_ACP *header, IStream *stream)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI owner_load(ITfContextOwnerServices *iface, ITfProperty *property, const TF_PERSISTENT_PROPERTY_HEADER_ACP *header, IStream *stream,
	ITfPersistentPropertyLoaderACP *loader)
{
	return E_NOTIMPL;
}

static HRESULT WINAPI owner_load_now(ITfContextOwnerServices *iface, ITfProperty *property) { return S_OK; }
static HRESULT WINAPI owner_range(ITfContextOwnerServices *iface, LONG from, LONG to, ITfRangeACP **out) { return make_range(of_owner(iface), from, to, out); }

static ITfContextOwnerServicesVtbl owner_methods = {context_ITfContextOwnerServices_iface_query, context_ITfContextOwnerServices_iface_add,
	context_ITfContextOwnerServices_iface_release, owner_layout, owner_status, owner_attribute, owner_save, owner_load, owner_load_now, owner_range};

/* A program that follows the mouse itself does so for input methods; without one nobody tells where it is. */
static HRESULT mouse_tracker(const context *self, ITfMouseTrackerACP **out) { return CALL(self->store, QueryInterface, &IID_ITfMouseTrackerACP, (void **)out); }

static HRESULT WINAPI mouse_listen(ITfMouseTracker *iface, ITfRange *part, ITfMouseSink *sink, DWORD *cookie)
{
	context *const self = OWNER(context, ITfMouseTracker_iface, iface);
	range *const place = range_of(self, part);
	ITfMouseTrackerACP *tracker;
	if (!place || !sink || !cookie)
		return E_INVALIDARG;
	if (FAILED(mouse_tracker(self, &tracker)))
		return E_NOTIMPL;
	const HRESULT result = CALL(tracker, AdviseMouseSink, &place->ITfRangeACP_iface, sink, cookie);
	CALL(tracker, Release);
	return result;
}

static HRESULT WINAPI mouse_deafen(ITfMouseTracker *iface, DWORD cookie)
{
	ITfMouseTrackerACP *tracker;
	if (FAILED(mouse_tracker(OWNER(context, ITfMouseTracker_iface, iface), &tracker)))
		return CONNECT_E_NOCONNECTION;
	const HRESULT result = CALL(tracker, UnadviseMouseSink, cookie);
	CALL(tracker, Release);
	return result;
}

static ITfMouseTrackerVtbl mouse_methods = {context_ITfMouseTracker_iface_query, context_ITfMouseTracker_iface_add, context_ITfMouseTracker_iface_release,
	mouse_listen, mouse_deafen};

/* ---- its values and who listens ---- */

static HRESULT WINAPI values_get(ITfCompartmentMgr *iface, REFGUID name, ITfCompartment **out)
{
	return compartments_get(&OWNER(context, ITfCompartmentMgr_iface, iface)->values, (IUnknown *)iface, name, out);
}

static HRESULT WINAPI values_clear(ITfCompartmentMgr *iface, TfClientId client, REFGUID name)
{
	return compartments_clear(&OWNER(context, ITfCompartmentMgr_iface, iface)->values, client, name);
}

static HRESULT WINAPI values_list(ITfCompartmentMgr *iface, IEnumGUID **out)
{
	return compartments_list(&OWNER(context, ITfCompartmentMgr_iface, iface)->values, out);
}

static ITfCompartmentMgrVtbl values_methods = {context_ITfCompartmentMgr_iface_query, context_ITfCompartmentMgr_iface_add,
	context_ITfCompartmentMgr_iface_release, values_get, values_clear, values_list};

static HRESULT WINAPI source_listen(ITfSource *iface, REFIID iid, IUnknown *sink, DWORD *cookie)
{
	static const IID *const known[] = {&IID_ITfTextEditSink, &status_sink, &layout_sink, &transaction_sink};
	return add_listener(&OWNER(context, ITfSource_iface, iface)->sinks, known, COUNT(known), iid, sink, cookie);
}

static HRESULT WINAPI source_deafen(ITfSource *iface, DWORD cookie) { return drop_listener(&OWNER(context, ITfSource_iface, iface)->sinks, cookie); }

static ITfSourceVtbl source_methods = {context_ITfSource_iface_query, context_ITfSource_iface_add, context_ITfSource_iface_release, source_listen, source_deafen};

/* Of the sinks that a service may have one of, there are none that anything here would call. */
static HRESULT WINAPI single_listen(ITfSourceSingle *iface, TfClientId client, REFIID iid, IUnknown *sink) { return iid && sink ? S_OK : E_INVALIDARG; }
static HRESULT WINAPI single_deafen(ITfSourceSingle *iface, TfClientId client, REFIID iid) { return iid ? S_OK : E_INVALIDARG; }

static ITfSourceSingleVtbl single_methods = {context_ITfSourceSingle_iface_query, context_ITfSourceSingle_iface_add, context_ITfSourceSingle_iface_release,
	single_listen, single_deafen};

/* ---- its life ---- */

HRESULT create_context(document *own, TfClientId client, IUnknown *source, ITfContext **out, TfEditCookie *cookie)
{
	*out = NULL;
	context *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	*self = (context){{&context_methods}, 1, {&source_methods}, {&single_methods}, {&values_methods}, {&insert_methods}, {&composition_methods},
		{&owner_methods}, {&mouse_methods}, {&sink_methods}, {&services_methods}, .client = client, .store_cookie = next_cookie()};
	InterlockedIncrement(&objects);
	HRESULT result = S_OK;
	if (source) {
		result = CALL(source, QueryInterface, &IID_ITextStoreACP, (void **)&self->store);
		if (FAILED(result)) {
			result = CALL(source, QueryInterface, &second_store, (void **)&self->store);
			self->second_store = SUCCEEDED(result);
		}
		CALL(source, QueryInterface, &IID_ITfContextOwnerCompositionSink, (void **)&self->composer);
		/* An owner of compositions may come without a text. */
		if (FAILED(result) && self->composer)
			result = S_OK;
	}
	if (SUCCEEDED(result) && !self->store) {
		result = create_store(&self->store);
		self->own_store = TRUE;
	}
	if (FAILED(result)) {
		self->store = NULL;
		CALL(&self->ITfContext_iface, Release);
		return E_INVALIDARG;
	}
	*cookie = self->store_cookie;
	*out = &self->ITfContext_iface;
	return S_OK;
}

/* The context comes onto a document's stack, and from then on hears of its text. */
HRESULT context_open(context *self, document *owner)
{
	const HRESULT result = CALL(self->store, AdviseSink, &IID_ITextStoreACPSink, (IUnknown *)&self->ITextStoreACPSink_iface,
		TS_AS_ALL_SINKS);
	if (FAILED(result))
		return result;
	CALL(&self->ITfContext_iface, AddRef);
	self->document = owner;
	return S_OK;
}

void context_close(context *self)
{
	const TfEditCookie cookie = self->cookie;
	const DWORD lock = self->lock;
	self->lock = TS_LF_READWRITE;
	self->cookie = next_cookie();
	while (self->compositions)
		terminate_composition(self->compositions, self->cookie);
	self->lock = lock;
	self->cookie = cookie;
	CALL(self->store, UnadviseSink, (IUnknown *)&self->ITextStoreACPSink_iface);
	self->document = NULL;
	for (session *one = self->sessions, *next; one; one = next) {
		next = one->next;
		remove_session(self, one);
		if (!one->awaited)
			free_session(one);
	}
	CALL(&self->ITfContext_iface, Release);
}
