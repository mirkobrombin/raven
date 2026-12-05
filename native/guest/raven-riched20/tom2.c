/* SPDX-License-Identifier: MIT */
#include "tom_private.h"

// Text object model 2. ITextRange2 extends the table of ITextSelection, and every range and the selection answer it with one table:
// what a selection answers, then the methods below in their documented order.

#define SELF(object) CONTAINING_RECORD((ITextRange *)(object), text_range, iface)
#define LACKING(name, ...) static HRESULT STDMETHODCALLTYPE name(ITextRange *iface, __VA_ARGS__) { ALIVE(SELF(iface)); return E_NOTIMPL; }

#define tomAllowFinalEOP 8

static HRESULT STDMETHODCALLTYPE get_cch(ITextRange *iface, LONG *out)
{
	OUT_ALIVE(SELF(iface), out);
	LONG start, end;
	tom_range_ends(SELF(iface), &start, &end);
	*out = end - start;
	return S_OK;
}

// One range is one subrange: there is no multiple selection.
static HRESULT STDMETHODCALLTYPE get_count(ITextRange *iface, LONG *out)
{
	OUT_ALIVE(SELF(iface), out);
	*out = 1;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_subrange(ITextRange *iface, LONG index, LONG *first, LONG *limit)
{
	ALIVE(SELF(iface));
	if (index || !first || !limit)
		return E_INVALIDARG;
	tom_range_ends(SELF(iface), first, limit);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE set_active_subrange(ITextRange *iface, LONG anchor, LONG active)
{
	ALIVE(SELF(iface));
	return anchor || active ? E_INVALIDARG : S_OK;
}

static HRESULT STDMETHODCALLTYPE get_duplicate2(ITextRange *iface, ITextRange **out)
{
	return ITextRange_GetDuplicate(iface, out);
}

static HRESULT STDMETHODCALLTYPE set_formatted2(ITextRange *iface, ITextRange *from)
{
	return ITextRange_SetFormattedText(iface, from);
}

static HRESULT STDMETHODCALLTYPE get_gravity(ITextRange *iface, LONG *out)
{
	OUT_ALIVE(SELF(iface), out);
	*out = SELF(iface)->gravity;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE set_gravity(ITextRange *iface, LONG value)
{
	ALIVE(SELF(iface));
	if (value < 0 || value > 4)
		return E_INVALIDARG;
	SELF(iface)->gravity = value;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_char2(ITextRange *iface, LONG *out, LONG offset)
{
	OUT_ALIVE(SELF(iface), out);
	LONG start, end;
	tom_range_ends(SELF(iface), &start, &end);
	const re_doc *doc = &SELF(iface)->owner->editor->doc;
	*out = start + offset >= 0 && start + offset < doc->length ? doc->text[start + offset] : 0;
	return S_OK;
}

