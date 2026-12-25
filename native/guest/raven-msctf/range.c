/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Places in the text of a program, which move along when the text before them changes. */
#include "document.h"

#define CHUNK 128
#define RUNS 32

static void range_free(range *self)
{
	if (self->next)
		self->next->place = self->place;
	*self->place = self->next;
	CALL(&self->owner->ITfContext_iface, Release);
	FREE(self);
}

static const interface_place range_places[] = {{&IID_IUnknown, 0}, {&IID_ITfRange, 0}, {&IID_ITfRangeACP, 0}};

UNKNOWN(range, range, ITfRangeACP_iface, ITfRangeACP)

static range *self_of(ITfRangeACP *iface) { return OWNER(range, ITfRangeACP_iface, iface); }

/* ---- moving along ---- */

/* Where a place goes when the text around it changes: one at the edge of the change stays before the new text or goes behind it as its gravity says. */
static LONG moved(LONG at, TfGravity gravity, const TS_TEXTCHANGE *change)
{
	if (at < change->acpStart || (at == change->acpStart && (gravity == TF_GRAVITY_BACKWARD || change->acpOldEnd > change->acpStart)))
		return at;
	if (at >= change->acpOldEnd)
		return at + change->acpNewEnd - change->acpOldEnd;
	return gravity == TF_GRAVITY_FORWARD ? change->acpNewEnd : change->acpStart;
}

void ranges_moved(context *self, const TS_TEXTCHANGE *change)
{
	for (range *one = self->ranges; one; one = one->next) {
		one->from = moved(one->from, one->start, change);
		one->to = max(moved(one->to, one->end, change), one->from);
	}
}

/* ---- reading ---- */

typedef struct {
	WCHAR text[CHUNK + 1];
	TS_RUNINFO runs[RUNS + 1];
	ULONG count, run_count;
	LONG next;
} chunk;

static HRESULT read_chunk(const context *owner, LONG from, LONG to, ULONG room, chunk *out)
{
	out->count = out->run_count = 0;
	out->next = from;
	HRESULT result = CALL(owner->store, GetText, from, to, out->text, min(room, CHUNK), &out->count, out->runs, RUNS, &out->run_count, &out->next);
	if (result == TS_E_INVALIDPOS)
		return TF_E_INVALIDPOS;
	/* A program that says nothing about runs has plain text only. */
	if (SUCCEEDED(result) && !out->run_count && out->count) {
		out->runs[0] = (TS_RUNINFO){out->count, TS_RT_PLAIN};
		out->run_count = 1;
	}
	return result;
}

static BOOL halts(WCHAR one, const TF_HALTCOND *halt)
{
	return one == TS_CHAR_REGION || (one == TS_CHAR_EMBEDDED && halt && (halt->dwFlags & TF_HF_OBJECT));
}

static LONG halt_place(const context *owner, const TF_HALTCOND *halt, LONG otherwise)
{
	const range *const other = halt ? range_of(owner, halt->pHaltRange) : NULL;
	return !other ? otherwise : halt->aHaltPos == TF_ANCHOR_START ? other->from : other->to;
}

/* Goes so many characters on, without counting the hidden ones, and says how many it were. */
static HRESULT walk_on(const context *owner, LONG *at, LONG wanted, const TF_HALTCOND *halt, LONG *passed)
{
	const LONG limit = halt_place(owner, halt, -1);
	chunk part;
	*passed = 0;
	while (*passed < wanted && (limit < 0 || *at < limit)) {
		const HRESULT result = read_chunk(owner, *at, limit, CHUNK, &part);
		ULONG character = 0;
		LONG place = *at;
		if (FAILED(result))
			return result;
		for (ULONG index = 0; index < part.run_count; ++index)
			for (ULONG step = 0; step < part.runs[index].uCount; ++step) {
				if (*passed == wanted) {
					*at = place;
					return S_OK;
				}
				if (part.runs[index].type == TS_RT_PLAIN) {
					if (halts(part.text[character++], halt)) {
						*at = place;
						return S_OK;
					}
					++*passed;
				}
				++place;
			}
		if (part.next <= *at)
			break;
		*at = part.next;
	}
	return S_OK;
}

static HRESULT walk_back(const context *owner, LONG *at, LONG wanted, const TF_HALTCOND *halt, LONG *passed)
{
	const LONG limit = halt_place(owner, halt, 0);
	chunk part;
	*passed = 0;
	while (*passed < wanted && *at > limit) {
		LONG from = max(limit, *at - CHUNK);
		/* A program may give less than it was asked for: the last piece before the place is the one to go back through. */
		for (;;) {
			const HRESULT result = read_chunk(owner, from, *at, CHUNK, &part);
			if (FAILED(result))
				return result;
			if (part.next >= *at)
				break;
			if (part.next <= from)
				return S_OK;
			from = part.next;
		}
		ULONG character = part.count;
		LONG place = *at;
		for (ULONG index = part.run_count; index-- > 0;)
			for (ULONG step = part.runs[index].uCount; step-- > 0;) {
				if (*passed == wanted) {
					*at = place;
					return S_OK;
				}
				if (part.runs[index].type == TS_RT_PLAIN) {
					if (halts(part.text[--character], halt)) {
						*at = place;
						return S_OK;
					}
					++*passed;
				}
				--place;
			}
		*at = place;
	}
	return S_OK;
}

static HRESULT walk(const context *owner, LONG *at, LONG wanted, const TF_HALTCOND *halt, LONG *passed)
{
	const HRESULT result = wanted < 0 ? walk_back(owner, at, -wanted, halt, passed) : walk_on(owner, at, wanted, halt, passed);
	if (wanted < 0)
		*passed = -*passed;
	return result;
}

static HRESULT WINAPI range_text(ITfRangeACP *iface, TfEditCookie cookie, DWORD flags, WCHAR *out, ULONG room, ULONG *count)
{
	range *const self = self_of(iface);
	chunk part;
	if (!count || (!out && room))
		return E_INVALIDARG;
	*count = 0;
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	const LONG to = (flags & TF_TF_IGNOREEND) ? -1 : self->to;
	LONG at = self->from;
	while (*count < room && (to < 0 || at < to)) {
		const HRESULT result = read_chunk(self->owner, at, to, room - *count, &part);
		if (FAILED(result))
			return result;
		CopyMemory(out + *count, part.text, part.count * sizeof *out);
		*count += part.count;
		if (part.next <= at)
			break;
		at = part.next;
	}
	if (flags & TF_TF_MOVESTART) {
		self->from = at;
		self->to = max(self->to, at);
	}
	return S_OK;
}

/* ---- writing ---- */

static HRESULT WINAPI range_set_text(ITfRangeACP *iface, TfEditCookie cookie, DWORD flags, const WCHAR *text, LONG length)
{
	range *const self = self_of(iface);
	context *const owner = self->owner;
	TS_TEXTCHANGE change;
	composition *made = NULL;
	if (!text && length)
		return E_INVALIDARG;
	if (!may_write(owner, cookie))
		return TF_E_NOLOCK;
	if (length < 0)
		length = lstrlenW(text);
	if (!composition_around(owner, self->from, self->to)) {
		const HRESULT started = start_composition(owner, self, NULL, &made);
		if (FAILED(started))
			return started;
		if (!made)
			return TF_E_COMPOSITION_REJECTED;
	}
	const LONG from = self->from;
	const HRESULT result = CALL(owner->store, SetText, (flags & TF_ST_CORRECTION) ? TS_ST_CORRECTION : 0, from, self->to, text ? text : L"", length, &change);
	if (SUCCEEDED(result)) {
		context_moved(owner, &change);
		self->from = change.acpStart;
		self->to = change.acpNewEnd;
		composition *const around = made ? made : composition_around(owner, self->from, self->to);
		if (around)
			tell_composer(around, NULL);
	}
	if (made) {
		end_composition(made);
		CALL(&made->ITfComposition_iface, Release);
	}
	return result;
}

static HRESULT WINAPI range_formatted(ITfRangeACP *iface, TfEditCookie cookie, IDataObject **out)
{
	const range *const self = self_of(iface);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return may_read(self->owner, cookie) ? CALL(self->owner->store, GetFormattedText, self->from, self->to, out) : TF_E_NOLOCK;
}

static HRESULT WINAPI range_embedded(ITfRangeACP *iface, TfEditCookie cookie, REFGUID service, REFIID riid, IUnknown **out)
{
	const range *const self = self_of(iface);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return may_read(self->owner, cookie) ? CALL(self->owner->store, GetEmbedded, self->from, service, riid, out) : TF_E_NOLOCK;
}

static HRESULT WINAPI range_embed(ITfRangeACP *iface, TfEditCookie cookie, DWORD flags, IDataObject *object)
{
	range *const self = self_of(iface);
	TS_TEXTCHANGE change;
	if (!object)
		return E_INVALIDARG;
	if (!may_write(self->owner, cookie))
		return TF_E_NOLOCK;
	const HRESULT result = CALL(self->owner->store, InsertEmbedded, flags, self->from, self->to, object, &change);
	if (SUCCEEDED(result)) {
		context_moved(self->owner, &change);
		self->from = change.acpStart;
		self->to = change.acpNewEnd;
	}
	return result;
}

/* ---- its two ends ---- */

static HRESULT WINAPI range_shift_start(ITfRangeACP *iface, TfEditCookie cookie, LONG wanted, LONG *passed, const TF_HALTCOND *halt)
{
	range *const self = self_of(iface);
	if (!passed)
		return E_INVALIDARG;
	*passed = 0;
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	const HRESULT result = walk(self->owner, &self->from, wanted, halt, passed);
	self->to = max(self->to, self->from);
	return result;
}

static HRESULT WINAPI range_shift_end(ITfRangeACP *iface, TfEditCookie cookie, LONG wanted, LONG *passed, const TF_HALTCOND *halt)
{
	range *const self = self_of(iface);
	if (!passed)
		return E_INVALIDARG;
	*passed = 0;
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	const HRESULT result = walk(self->owner, &self->to, wanted, halt, passed);
	self->from = min(self->from, self->to);
	return result;
}

static HRESULT other_end(const range *self, TfEditCookie cookie, ITfRange *with, TfAnchor anchor, LONG *out)
{
	const range *const other = range_of(self->owner, with);
	if (!with)
		return E_INVALIDARG;
	if (!other)
		return TF_E_NOTOWNEDRANGE;
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	*out = anchor == TF_ANCHOR_START ? other->from : other->to;
	return S_OK;
}

static HRESULT WINAPI range_start_to(ITfRangeACP *iface, TfEditCookie cookie, ITfRange *with, TfAnchor anchor)
{
	range *const self = self_of(iface);
	const HRESULT result = other_end(self, cookie, with, anchor, &self->from);
	self->to = max(self->to, self->from);
	return result;
}

static HRESULT WINAPI range_end_to(ITfRangeACP *iface, TfEditCookie cookie, ITfRange *with, TfAnchor anchor)
{
	range *const self = self_of(iface);
	const HRESULT result = other_end(self, cookie, with, anchor, &self->to);
	self->from = min(self->from, self->to);
	return result;
}

/* Texts with regions mark each border with a character of its own. */
static HRESULT shift_region(range *self, TfEditCookie cookie, LONG *at, TfShiftDir direction, BOOL *none)
{
	TS_STATUS status = {0, 0};
	if (!none)
		return E_INVALIDARG;
	*none = TRUE;
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	const HRESULT result = CALL(self->owner->store, GetStatus, &status);
	if (FAILED(result) || !(status.dwStaticFlags & TS_SS_REGIONS))
		return result;
	LONG passed, place = *at;
	chunk part;
	const HRESULT walked = walk(self->owner, &place, direction == TF_SD_BACKWARD ? -MAXLONG : MAXLONG, NULL, &passed);
	if (FAILED(walked))
		return walked;
	const LONG border = direction == TF_SD_BACKWARD ? place - 1 : place;
	if (border >= 0 && SUCCEEDED(read_chunk(self->owner, border, border + 1, 1, &part)) && part.count && part.text[0] == TS_CHAR_REGION) {
		*at = direction == TF_SD_BACKWARD ? border : border + 1;
		*none = FALSE;
	}
	return S_OK;
}

static HRESULT WINAPI range_start_region(ITfRangeACP *iface, TfEditCookie cookie, TfShiftDir direction, BOOL *none)
{
	range *const self = self_of(iface);
	const HRESULT result = shift_region(self, cookie, &self->from, direction, none);
	self->to = max(self->to, self->from);
	return result;
}

static HRESULT WINAPI range_end_region(ITfRangeACP *iface, TfEditCookie cookie, TfShiftDir direction, BOOL *none)
{
	range *const self = self_of(iface);
	const HRESULT result = shift_region(self, cookie, &self->to, direction, none);
	self->from = min(self->from, self->to);
	return result;
}

static HRESULT WINAPI range_empty(ITfRangeACP *iface, TfEditCookie cookie, BOOL *out)
{
	const range *const self = self_of(iface);
	if (!out)
		return E_INVALIDARG;
	*out = FALSE;
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	*out = self->from == self->to;
	return S_OK;
}

static HRESULT WINAPI range_collapse(ITfRangeACP *iface, TfEditCookie cookie, TfAnchor anchor)
{
	range *const self = self_of(iface);
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	if (anchor == TF_ANCHOR_START)
		self->to = self->from;
	else
		self->from = self->to;
	return S_OK;
}

static HRESULT compare(const range *self, LONG own, TfEditCookie cookie, ITfRange *with, TfAnchor anchor, LONG *out)
{
	LONG other;
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	const HRESULT result = other_end(self, cookie, with, anchor, &other);
	if (SUCCEEDED(result))
		*out = (own > other) - (own < other);
	return result;
}

static HRESULT WINAPI range_compare_start(ITfRangeACP *iface, TfEditCookie cookie, ITfRange *with, TfAnchor anchor, LONG *out)
{
	return compare(self_of(iface), self_of(iface)->from, cookie, with, anchor, out);
}

static HRESULT WINAPI range_compare_end(ITfRangeACP *iface, TfEditCookie cookie, ITfRange *with, TfAnchor anchor, LONG *out)
{
	return compare(self_of(iface), self_of(iface)->to, cookie, with, anchor, out);
}

static HRESULT WINAPI range_equal_start(ITfRangeACP *iface, TfEditCookie cookie, ITfRange *with, TfAnchor anchor, BOOL *out)
{
	LONG order = 1;
	const HRESULT result = range_compare_start(iface, cookie, with, anchor, out ? &order : NULL);
	if (out)
		*out = SUCCEEDED(result) && !order;
	return result;
}

static HRESULT WINAPI range_equal_end(ITfRangeACP *iface, TfEditCookie cookie, ITfRange *with, TfAnchor anchor, BOOL *out)
{
	LONG order = 1;
	const HRESULT result = range_compare_end(iface, cookie, with, anchor, out ? &order : NULL);
	if (out)
		*out = SUCCEEDED(result) && !order;
	return result;
}

static HRESULT WINAPI range_may_insert(ITfRangeACP *iface, TfEditCookie cookie, ULONG count, BOOL *fine)
{
	range *const self = self_of(iface);
	LONG from, to;
	if (!fine)
		return E_INVALIDARG;
	*fine = FALSE;
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	if (SUCCEEDED(CALL(self->owner->store, QueryInsert, self->from, self->to, count, &from, &to)) && from >= 0 && to >= from) {
		self->from = from;
		self->to = to;
		*fine = TRUE;
	}
	return S_OK;
}

static HRESULT WINAPI range_gravity(ITfRangeACP *iface, TfGravity *start, TfGravity *end)
{
	const range *const self = self_of(iface);
	if (!start || !end)
		return E_INVALIDARG;
	*start = self->start;
	*end = self->end;
	return S_OK;
}

static HRESULT WINAPI range_set_gravity(ITfRangeACP *iface, TfEditCookie cookie, TfGravity start, TfGravity end)
{
	range *const self = self_of(iface);
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	self->start = start;
	self->end = end;
	return S_OK;
}

static HRESULT WINAPI range_clone(ITfRangeACP *iface, ITfRange **out)
{
	const range *const self = self_of(iface);
	range *made;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	const HRESULT result = create_range(self->owner, self->from, self->to, &made);
	if (FAILED(result))
		return result;
	made->start = self->start;
	made->end = self->end;
	*out = (ITfRange *)&made->ITfRangeACP_iface;
	return S_OK;
}

static HRESULT WINAPI range_context(ITfRangeACP *iface, ITfContext **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = &self_of(iface)->owner->ITfContext_iface;
	CALL(*out, AddRef);
	return S_OK;
}

static HRESULT WINAPI range_extent(ITfRangeACP *iface, LONG *from, LONG *count)
{
	const range *const self = self_of(iface);
	if (!from || !count)
		return E_INVALIDARG;
	*from = self->from;
	*count = self->to - self->from;
	return S_OK;
}

static HRESULT WINAPI range_set_extent(ITfRangeACP *iface, LONG from, LONG count)
{
	range *const self = self_of(iface);
	if (from < 0 || count < 0)
		return E_INVALIDARG;
	self->from = from;
	self->to = from + count;
	return S_OK;
}

static ITfRangeACPVtbl range_methods = {range_ITfRangeACP_iface_query, range_ITfRangeACP_iface_add, range_ITfRangeACP_iface_release, range_text,
	range_set_text, range_formatted, range_embedded, range_embed, range_shift_start, range_shift_end, range_start_to, range_end_to, range_start_region,
	range_end_region, range_empty, range_collapse, range_equal_start, range_equal_end, range_compare_start, range_compare_end, range_may_insert,
	range_gravity, range_set_gravity, range_clone, range_context, range_extent, range_set_extent};

HRESULT create_range(context *owner, LONG from, LONG to, range **out)
{
	*out = NULL;
	range *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	*self = (range){{&range_methods}, 1, owner, from, to, TF_GRAVITY_BACKWARD, TF_GRAVITY_FORWARD, owner->ranges, &owner->ranges};
	if (owner->ranges)
		owner->ranges->place = &self->next;
	owner->ranges = self;
	CALL(&owner->ITfContext_iface, AddRef);
	InterlockedIncrement(&objects);
	*out = self;
	return S_OK;
}

range *range_of(const context *owner, ITfRange *iface)
{
	if (!iface || (const void *)iface->lpVtbl != (const void *)&range_methods)
		return NULL;
	range *const self = self_of((ITfRangeACP *)iface);
	return self->owner == owner ? self : NULL;
}
