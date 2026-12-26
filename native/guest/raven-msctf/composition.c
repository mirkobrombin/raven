/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Text that is still being composed: the input method holds it, and the program hears when it begins, changes and ends. */
#include "document.h"

static void composition_free(composition *self)
{
	if (self->extent)
		CALL(&self->extent->ITfRangeACP_iface, Release);
	if (self->sink)
		CALL(self->sink, Release);
	FREE(self);
}

static const interface_place composition_places[] = {
	{&IID_IUnknown, offsetof(composition, ITfComposition_iface)},
	{&IID_ITfComposition, offsetof(composition, ITfComposition_iface)},
	{&IID_ITfCompositionView, offsetof(composition, ITfCompositionView_iface)},
};

UNKNOWN(composition, composition, ITfComposition_iface, ITfComposition)
UNKNOWN(composition, composition, ITfCompositionView_iface, ITfCompositionView)

static HRESULT extent_of(const composition *self, ITfRange **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return self->owner ? CALL(&self->extent->ITfRangeACP_iface, Clone, out) : E_UNEXPECTED;
}

static HRESULT WINAPI composition_range(ITfComposition *iface, ITfRange **out)
{
	return extent_of(OWNER(composition, ITfComposition_iface, iface), out);
}

static HRESULT WINAPI view_range(ITfCompositionView *iface, ITfRange **out)
{
	return extent_of(OWNER(composition, ITfCompositionView_iface, iface), out);
}

static HRESULT WINAPI view_class(ITfCompositionView *iface, CLSID *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = (CLSID){0};
	return S_OK;
}

void tell_composer(composition *self, range *now)
{
	if (self->owner && self->owner->composer)
		CALL(self->owner->composer, OnUpdateComposition, &self->ITfCompositionView_iface, (ITfRange *)(now ? &now->ITfRangeACP_iface : NULL));
}

/* Moves one end, which the program hears of before it happens. */
static HRESULT shift(composition *self, TfEditCookie cookie, ITfRange *to, BOOL start)
{
	range *now;
	if (!self->owner)
		return E_UNEXPECTED;
	const range *const place = range_of(self->owner, to);
	if (!place)
		return E_INVALIDARG;
	if (!may_write(self->owner, cookie))
		return TF_E_NOLOCK;
	const LONG at = start ? place->from : place->to, from = start ? at : self->extent->from, end = start ? self->extent->to : at;
	const HRESULT result = create_range(self->owner, min(from, end), max(from, end), &now);
	if (FAILED(result))
		return result;
	tell_composer(self, now);
	const LONG before = start ? self->extent->from : self->extent->to;
	context_changed(self->owner, &composing_property, min(before, at), max(before, at));
	self->extent->from = now->from;
	self->extent->to = now->to;
	CALL(&now->ITfRangeACP_iface, Release);
	return S_OK;
}

static HRESULT WINAPI composition_shift_start(ITfComposition *iface, TfEditCookie cookie, ITfRange *to)
{
	return shift(OWNER(composition, ITfComposition_iface, iface), cookie, to, TRUE);
}

static HRESULT WINAPI composition_shift_end(ITfComposition *iface, TfEditCookie cookie, ITfRange *to)
{
	return shift(OWNER(composition, ITfComposition_iface, iface), cookie, to, FALSE);
}

static HRESULT WINAPI composition_end(ITfComposition *iface, TfEditCookie cookie)
{
	composition *const self = OWNER(composition, ITfComposition_iface, iface);
	if (!self->owner)
		return E_UNEXPECTED;
	if (!may_write(self->owner, cookie))
		return TF_E_NOLOCK;
	end_composition(self);
	return S_OK;
}

/* The context lets go of it, and so does it of the context. */
void end_composition(composition *self)
{
	context *const owner = self->owner;
	if (!owner)
		return;
	composition **place = &owner->compositions;
	while (*place && *place != self)
		place = &(*place)->next;
	if (*place)
		*place = self->next;
	if (owner->composer)
		CALL(owner->composer, OnEndComposition, &self->ITfCompositionView_iface);
	context_changed(owner, &composing_property, self->extent->from, self->extent->to);
	self->owner = NULL;
	CALL(&self->extent->ITfRangeACP_iface, Release);
	self->extent = NULL;
	CALL(&self->ITfComposition_iface, Release);
}

void terminate_composition(composition *self, TfEditCookie cookie)
{
	CALL(&self->ITfComposition_iface, AddRef);
	if (self->owner && self->sink)
		CALL(self->sink, OnCompositionTerminated, cookie, &self->ITfComposition_iface);
	end_composition(self);
	CALL(&self->ITfComposition_iface, Release);
}

/* A composition the program does not want is none, without an error. */
HRESULT start_composition(context *owner, range *extent, ITfCompositionSink *sink, composition **out)
{
	static ITfCompositionVtbl methods = {composition_ITfComposition_iface_query, composition_ITfComposition_iface_add,
		composition_ITfComposition_iface_release, composition_range, composition_shift_start, composition_shift_end, composition_end};
	static ITfCompositionViewVtbl view_methods = {composition_ITfCompositionView_iface_query, composition_ITfCompositionView_iface_add,
		composition_ITfCompositionView_iface_release, view_class, view_range};
	BOOL fine = TRUE;
	*out = NULL;
	composition *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	*self = (composition){{&methods}, 1, {&view_methods}, owner};
	InterlockedIncrement(&objects);
	HRESULT result = create_range(owner, extent->from, extent->to, &self->extent);
	if (SUCCEEDED(result) && owner->composer)
		result = CALL(owner->composer, OnStartComposition, &self->ITfCompositionView_iface, &fine);
	if (FAILED(result) || !fine) {
		CALL(&self->ITfComposition_iface, Release);
		return result;
	}
	if (sink) {
		CALL(sink, AddRef);
		self->sink = sink;
	}
	self->next = owner->compositions;
	owner->compositions = self;
	CALL(&self->ITfComposition_iface, AddRef);
	context_changed(owner, &composing_property, extent->from, extent->to);
	*out = self;
	return S_OK;
}

composition *composition_around(const context *owner, LONG from, LONG to)
{
	composition *one = owner->compositions;
	while (one && (one->extent->from > from || one->extent->to < to))
		one = one->next;
	return one;
}

composition *composition_of(const context *owner, ITfCompositionView *iface)
{
	composition *one = owner->compositions;
	while (one && &one->ITfCompositionView_iface != iface)
		one = one->next;
	return one;
}

HRESULT list_compositions(context *owner, const range *within, IEnumITfCompositionView **out)
{
	ITfCompositionView **all = NULL;
	ULONG count = 0, room = 0;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	for (composition *one = owner->compositions; one; one = one->next) {
		if (within && (one->extent->from > within->to || one->extent->to < within->from))
			continue;
		ITfCompositionView **const place = grow((void **)&all, &count, &room, sizeof *all);
		if (place)
			*place = &one->ITfCompositionView_iface;
	}
	const HRESULT result = create_list(LIST_COMPOSITIONS, all, count, (void **)out);
	FREE(all);
	return result;
}
