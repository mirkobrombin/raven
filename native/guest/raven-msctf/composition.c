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
