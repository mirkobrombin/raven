/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Values along the text of a context: how input methods want a part shown, or that it is still being composed. */
#include "document.h"

const GUID composing_property = {0xe12ac060, 0xaf15, 0x11d2, {0xaf, 0xc5, 0x00, 0x10, 0x5a, 0x27, 0x99, 0xb5}};

static property *self_of(ITfProperty *iface) { return OWNER(property, ITfProperty_iface, iface); }

static void drop_run(property *self, ULONG index)
{
	VARIANT value = self->runs[index].value;
	--self->count;
	MoveMemory(self->runs + index, self->runs + index + 1, (self->count - index) * sizeof *self->runs);
	VariantClear(&value);
}

/* Takes the part out of every run, and what is empty then goes away. */
static HRESULT cut(property *self, LONG from, LONG to)
{
	for (ULONG index = 0; index < self->count;) {
		run *const one = &self->runs[index];
		if (one->to <= from || one->from >= to) {
			++index;
		} else if (one->from < from && one->to > to) {
			run *const rest = grow((void **)&self->runs, &self->count, &self->room, sizeof *rest);
			if (!rest)
				return E_OUTOFMEMORY;
			*rest = (run){to, self->runs[index].to, {.vt = VT_EMPTY}};
			copy_value(&rest->value, &self->runs[index].value);
			self->runs[index].to = from;
			++index;
		} else if (one->from < from) {
			one->to = from;
			++index;
		} else if (one->to > to) {
			one->from = to;
			++index;
		} else {
			drop_run(self, index);
		}
	}
	return S_OK;
}

/* Whether the parts being composed are what the property says, which changes with every composition. */
static void refresh(property *self)
{
	if (!IsEqualGUID(&self->name, &composing_property))
		return;
	self->count = 0;
	for (const composition *one = self->owner->compositions; one; one = one->next) {
		run *const place = one->extent->to > one->extent->from ? grow((void **)&self->runs, &self->count, &self->room, sizeof *place) : NULL;
		if (place)
			*place = (run){one->extent->from, one->extent->to, {.vt = VT_I4, .lVal = 1}};
	}
}

/* Only what was replaced loses its value. Text put into the middle of a run parts it. */
void properties_moved(context *self, const TS_TEXTCHANGE *change)
{
	const LONG by = change->acpNewEnd - change->acpOldEnd;
	if (!by && change->acpOldEnd == change->acpStart)
		return;
	for (property *one = self->properties; one; one = one->next) {
		if (IsEqualGUID(&one->name, &composing_property))
			continue;
		cut(one, change->acpStart, change->acpOldEnd);
		for (ULONG index = 0; index < one->count; ++index) {
			run *const part = &one->runs[index];
			if (part->from >= change->acpOldEnd) {
				part->from += by;
				part->to += by;
			}
		}
	}
}

/* The run that covers the whole part; an empty part is where it stands. */
static run *covering(property *self, LONG from, LONG to)
{
	refresh(self);
	for (ULONG index = 0; index < self->count; ++index)
		if (self->runs[index].from <= from && self->runs[index].to >= to && self->runs[index].to > from)
			return &self->runs[index];
	return NULL;
}

static HRESULT value_at(property *self, LONG from, LONG to, VARIANT *out)
{
	const run *const found = covering(self, from, to);
	VariantInit(out);
	return found ? copy_value(out, &found->value) : S_FALSE;
}

/* ---- the interface ---- */

static HRESULT WINAPI property_query(ITfProperty *iface, REFIID riid, void **out)
{
	static const interface_place places[] = {{&IID_IUnknown, 0}, {&IID_ITfReadOnlyProperty, 0}, {&IID_ITfProperty, 0}};
	return find_interface(iface, places, COUNT(places), riid, out);
}

static ULONG WINAPI property_add(ITfProperty *iface) { return CALL(&self_of(iface)->owner->ITfContext_iface, AddRef); }
static ULONG WINAPI property_release(ITfProperty *iface) { return CALL(&self_of(iface)->owner->ITfContext_iface, Release); }

static HRESULT WINAPI property_type(ITfProperty *iface, GUID *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = self_of(iface)->name;
	return S_OK;
}

static int by_place(const LONG *one, const LONG *other) { return (*one > *other) - (*one < *other); }

/* The parts between the places, which are put in order; single ones count once. */
static HRESULT list_parts(context *owner, LONG *places, ULONG count, BOOL (*wanted)(const void *self, LONG from, LONG to), const void *self, IEnumTfRanges **out)
{
	for (ULONG index = 1; index < count; ++index)
		for (ULONG at = index; at && by_place(&places[at - 1], &places[at]) > 0; --at) {
			const LONG kept = places[at];
			places[at] = places[at - 1];
			places[at - 1] = kept;
		}
	range **const all = ALLOC((count + 1) * sizeof *all);
	ULONG made = 0;
	HRESULT result = all ? S_OK : E_OUTOFMEMORY;
	for (ULONG index = 1; SUCCEEDED(result) && index < count; ++index)
		if (places[index] > places[index - 1] && (!wanted || wanted(self, places[index - 1], places[index]))) {
			result = create_range(owner, places[index - 1], places[index], &all[made]);
			made += SUCCEEDED(result);
		}
	if (SUCCEEDED(result))
		result = create_list(LIST_RANGES, all, made, (void **)out);
	for (ULONG index = 0; index < made; ++index)
		CALL(&all[index]->ITfRangeACP_iface, Release);
	FREE(all);
	return result;
}

static BOOL has_value(const void *self, LONG from, LONG to)
{
	const property *const own = self;
	for (ULONG index = 0; index < own->count; ++index)
		if (own->runs[index].from <= from && own->runs[index].to >= to)
			return TRUE;
	return FALSE;
}

/* The text that a list of parts is about: the given range or all there is. */
static HRESULT whole(context *owner, TfEditCookie cookie, ITfRange *target, LONG *from, LONG *to)
{
	const range *const part = range_of(owner, target);
	if (target && !part)
		return E_INVALIDARG;
	if (!may_read(owner, cookie))
		return TF_E_NOLOCK;
	*from = part ? part->from : 0;
	*to = part ? part->to : 0;
	return part ? S_OK : context_end(owner, to);
}

static HRESULT WINAPI property_ranges(ITfProperty *iface, TfEditCookie cookie, IEnumTfRanges **out, ITfRange *target)
{
	property *const self = self_of(iface);
	LONG from, to;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	HRESULT result = whole(self->owner, cookie, target, &from, &to);
	if (FAILED(result))
		return result;
	refresh(self);
	LONG *const places = ALLOC((self->count * 2 + 1) * sizeof *places);
	ULONG count = 0;
	if (!places)
		return E_OUTOFMEMORY;
	for (ULONG index = 0; index < self->count; ++index)
		if (self->runs[index].to > from && self->runs[index].from < to) {
			places[count++] = max(self->runs[index].from, from);
			places[count++] = min(self->runs[index].to, to);
		}
	result = list_parts(self->owner, places, count, has_value, self, out);
	FREE(places);
	return result;
}

static HRESULT WINAPI property_value(ITfProperty *iface, TfEditCookie cookie, ITfRange *part, VARIANT *out)
{
	property *const self = self_of(iface);
	const range *const place = range_of(self->owner, part);
	if (!place || !out)
		return E_INVALIDARG;
	VariantInit(out);
	return may_read(self->owner, cookie) ? value_at(self, place->from, place->to, out) : TF_E_NOLOCK;
}

static HRESULT WINAPI property_context(ITfProperty *iface, ITfContext **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = &self_of(iface)->owner->ITfContext_iface;
	CALL(*out, AddRef);
	return S_OK;
}

static HRESULT WINAPI property_find(ITfProperty *iface, TfEditCookie cookie, ITfRange *part, ITfRange **out, TfAnchor anchor)
{
	property *const self = self_of(iface);
	const range *const place = range_of(self->owner, part);
	range *made;
	if (!place || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	const LONG at = anchor == TF_ANCHOR_START ? place->from : max(place->to - 1, place->from);
	const run *const found = covering(self, at, at);
	if (!found)
		return S_FALSE;
	const HRESULT result = create_range(self->owner, found->from, found->to, &made);
	if (SUCCEEDED(result))
		*out = (ITfRange *)&made->ITfRangeACP_iface;
	return result;
}

/* Values that are read from a program's file later: nothing here keeps files. */
static HRESULT WINAPI property_set_store(ITfProperty *iface, TfEditCookie cookie, ITfRange *part, ITfPropertyStore *store) { return E_NOTIMPL; }

static HRESULT change_part(property *self, TfEditCookie cookie, LONG from, LONG to, const VARIANT *value)
{
	if (IsEqualGUID(&self->name, &composing_property))
		return TF_E_READONLY;
	if (!may_write(self->owner, cookie))
		return TF_E_NOLOCK;
	HRESULT result = cut(self, from, to);
	if (SUCCEEDED(result) && value) {
		run made = {from, to, {.vt = VT_EMPTY}};
		result = copy_value(&made.value, value);
		run *const place = SUCCEEDED(result) ? grow((void **)&self->runs, &self->count, &self->room, sizeof *place) : NULL;
		if (place)
			*place = made;
		else if (SUCCEEDED(result))
			result = E_OUTOFMEMORY;
	}
	context_changed(self->owner, &self->name, from, to);
	return result;
}

static HRESULT WINAPI property_set(ITfProperty *iface, TfEditCookie cookie, ITfRange *part, const VARIANT *value)
{
	property *const self = self_of(iface);
	const range *const place = range_of(self->owner, part);
	if (!place || !value || value->vt == VT_EMPTY || place->from == place->to)
		return E_INVALIDARG;
	return change_part(self, cookie, place->from, place->to, value);
}

static HRESULT WINAPI property_clear(ITfProperty *iface, TfEditCookie cookie, ITfRange *part)
{
	property *const self = self_of(iface);
	const range *const place = range_of(self->owner, part);
	if (part && !place)
		return E_INVALIDARG;
	return change_part(self, cookie, place ? place->from : 0, place ? place->to : MAXLONG, NULL);
}

static property *find_property(context *owner, REFGUID name)
{
	static ITfPropertyVtbl methods = {property_query, property_add, property_release, property_type, property_ranges, property_value, property_context,
		property_find, property_set_store, property_set, property_clear};
	property *one = owner->properties;
	while (one && !IsEqualGUID(&one->name, name))
		one = one->next;
	if (!one && (one = ALLOC(sizeof *one))) {
		*one = (property){{&methods}, owner, *name, .next = owner->properties};
		owner->properties = one;
	}
	return one;
}

HRESULT get_property(context *owner, REFGUID name, ITfProperty **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!name)
		return E_INVALIDARG;
	property *const found = find_property(owner, name);
	if (!found)
		return E_OUTOFMEMORY;
	*out = &found->ITfProperty_iface;
	CALL(*out, AddRef);
	return S_OK;
}

HRESULT list_properties(context *owner, IEnumTfProperties **out)
{
	ULONG count = 0;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	for (const property *one = owner->properties; one; one = one->next)
		++count;
	ITfProperty **const all = ALLOC((count + 1) * sizeof *all);
	if (!all)
		return E_OUTOFMEMORY;
	count = 0;
	for (property *one = owner->properties; one; one = one->next)
		all[count++] = &one->ITfProperty_iface;
	const HRESULT result = create_list(LIST_PROPERTIES, all, count, (void **)out);
	FREE(all);
	return result;
}

void properties_free(context *self)
{
	while (self->properties) {
		property *const one = self->properties;
		self->properties = one->next;
		while (one->count)
			drop_run(one, one->count - 1);
		FREE(one->runs);
		FREE(one);
	}
}

/* ---- several at once, and what the program itself says about its text ---- */

typedef struct {
	ITfReadOnlyProperty ITfReadOnlyProperty_iface;
	LONG references;
	context *owner;
	BOOL together;                  /* the values come as a list */
	ULONG count, app_count;         /* the program's own names stand behind the others */
	GUID names[1];
} tracker;

static void tracker_free(tracker *self)
{
	CALL(&self->owner->ITfContext_iface, Release);
	FREE(self);
}

static const interface_place tracker_places[] = {{&IID_IUnknown, 0}, {&IID_ITfReadOnlyProperty, 0}};

UNKNOWN(tracker, tracker, ITfReadOnlyProperty_iface, ITfReadOnlyProperty)

static HRESULT WINAPI tracker_type(ITfReadOnlyProperty *iface, GUID *out)
{
	const tracker *const self = (tracker *)iface;
	if (!out)
		return E_INVALIDARG;
	*out = self->together ? (GUID){0} : self->names[0];
	return S_OK;
}

/* What the program says the text looks like at a place. */
static HRESULT app_value(context *owner, LONG at, REFGUID name, VARIANT *out)
{
	TS_ATTRVAL value = {.varValue.vt = VT_EMPTY};
	ULONG fetched = 0;
	VariantInit(out);
	HRESULT result = CALL(owner->store, RequestAttrsAtPosition, at, 1, name, 0);
	if (SUCCEEDED(result))
		result = CALL(owner->store, RetrieveRequestedAttrs, 1, &value, &fetched);
	if (FAILED(result))
		return result;
	if (!fetched || !IsEqualGUID(&value.idAttr, name))
		return S_FALSE;
	*out = value.varValue;
	return S_OK;
}

static HRESULT WINAPI tracker_ranges(ITfReadOnlyProperty *iface, TfEditCookie cookie, IEnumTfRanges **out, ITfRange *target)
{
	tracker *const self = (tracker *)iface;
	const ULONG own_count = self->count - self->app_count;
	LONG from, to, *places = NULL;
	ULONG count = 0, room = 0;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!target)
		return E_INVALIDARG;
	HRESULT result = whole(self->owner, cookie, target, &from, &to);
	if (FAILED(result))
		return result;
	for (ULONG index = 0; index < self->count + 2; ++index) {
		property *const one = index < own_count ? find_property(self->owner, &self->names[index]) : NULL;
		if (one)
			refresh(one);
		for (ULONG part = 0; one && part < one->count * 2; ++part) {
			const LONG at = part & 1 ? one->runs[part / 2].to : one->runs[part / 2].from;
			LONG *const place = at > from && at < to ? grow((void **)&places, &count, &room, sizeof *places) : NULL;
			if (place)
				*place = at;
		}
		if (index >= self->count) {
			LONG *const place = grow((void **)&places, &count, &room, sizeof *places);
			if (place)
				*place = index == self->count ? from : to;
		}
	}
	for (LONG at = from; self->app_count && at < to;) {
		LONG next = to, offset;
		BOOL found = FALSE;
		if (FAILED(CALL(self->owner->store, FindNextAttrTransition, at, to, self->app_count, &self->names[own_count], 0, &next, &found, &offset)) || !found ||
			next <= at)
			break;
		LONG *const place = grow((void **)&places, &count, &room, sizeof *places);
		if (place)
			*place = next;
		at = next;
	}
	result = list_parts(self->owner, places, count, NULL, NULL, out);
	FREE(places);
	return result;
}

static HRESULT WINAPI tracker_value(ITfReadOnlyProperty *iface, TfEditCookie cookie, ITfRange *part, VARIANT *out)
{
	tracker *const self = (tracker *)iface;
	const range *const place = range_of(self->owner, part);
	if (!place || !out)
		return E_INVALIDARG;
	VariantInit(out);
	if (!may_read(self->owner, cookie))
		return TF_E_NOLOCK;
	if (!self->together)
		return app_value(self->owner, place->from, &self->names[0], out);
	TF_PROPERTYVAL *const all = ALLOC(self->count * sizeof *all + 1);
	if (!all)
		return E_OUTOFMEMORY;
	for (ULONG index = 0; index < self->count; ++index) {
		all[index].guidId = self->names[index];
		property *const one = index < self->count - self->app_count ? find_property(self->owner, &self->names[index]) : NULL;
		if (one)
			value_at(one, place->from, place->to, &all[index].varValue);
		else
			app_value(self->owner, place->from, &self->names[index], &all[index].varValue);
	}
	const HRESULT result = create_list(LIST_VALUES, all, self->count, (void **)&out->punkVal);
	if (SUCCEEDED(result))
		out->vt = VT_UNKNOWN;
	for (ULONG index = 0; index < self->count; ++index)
		VariantClear(&all[index].varValue);
	FREE(all);
	return result;
}

static HRESULT WINAPI tracker_context(ITfReadOnlyProperty *iface, ITfContext **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = &((tracker *)iface)->owner->ITfContext_iface;
	CALL(*out, AddRef);
	return S_OK;
}

static HRESULT create_tracker(context *owner, BOOL together, const GUID **names, ULONG count, const GUID **app_names, ULONG app_count, ITfReadOnlyProperty **out)
{
	static ITfReadOnlyPropertyVtbl methods = {tracker_ITfReadOnlyProperty_iface_query, tracker_ITfReadOnlyProperty_iface_add,
		tracker_ITfReadOnlyProperty_iface_release, tracker_type, tracker_ranges, tracker_value, tracker_context};
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if ((count && !names) || (app_count && !app_names) || count > 1024 || app_count > 1024)
		return E_INVALIDARG;
	tracker *const self = ALLOC(sizeof *self + (count + app_count) * sizeof (GUID));
	if (!self)
		return E_OUTOFMEMORY;
	*self = (tracker){{&methods}, 1, owner, together, count + app_count, app_count};
	for (ULONG index = 0; index < count + app_count; ++index)
		self->names[index] = index < count ? *names[index] : *app_names[index - count];
	CALL(&owner->ITfContext_iface, AddRef);
	InterlockedIncrement(&objects);
	*out = &self->ITfReadOnlyProperty_iface;
	return S_OK;
}

HRESULT track_properties(context *owner, const GUID **names, ULONG count, const GUID **app_names, ULONG app_count, ITfReadOnlyProperty **out)
{
	return create_tracker(owner, TRUE, names, count, app_names, app_count, out);
}

HRESULT get_app_property(context *owner, REFGUID name, ITfReadOnlyProperty **out)
{
	return name ? create_tracker(owner, FALSE, NULL, 0, (const GUID *[]){name}, 1, out) : E_INVALIDARG;
}
