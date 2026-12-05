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

// Without tomAllowFinalEOP a range that reaches the end leaves out the story's final mark.
static HRESULT STDMETHODCALLTYPE get_text2(ITextRange *iface, LONG flags, BSTR *out)
{
	text_range *self = SELF(iface);
	OUT_ALIVE(self, out);
	LONG start, end;
	tom_range_ends(self, &start, &end);
	const re_doc *doc = &self->owner->editor->doc;
	if (!(flags & tomAllowFinalEOP) && end >= doc->length && end > start)
		end = doc->length - 1;
	*out = start < end ? SysAllocStringLen(doc->text + start, end - start) : SysAllocString(L"");
	return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE set_text2(ITextRange *iface, LONG flags, BSTR text)
{
	(void)flags;
	return ITextRange_SetText(iface, text);
}

static HRESULT STDMETHODCALLTYPE get_property(ITextRange *iface, LONG type, LONG *out)
{
	(void)type;
	OUT_ALIVE(SELF(iface), out);
	*out = 0;
	return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE set_property(ITextRange *iface, LONG type, LONG value)
{
	(void)type; (void)value;
	ALIVE(SELF(iface));
	return E_INVALIDARG;
}

LACKING(get_cells, IUnknown **out)
LACKING(get_column, IUnknown **out)
LACKING(get_font2, void **out)
LACKING(set_font2, void *font)
LACKING(get_formatted2, ITextRange **out)
LACKING(get_para2, void **out)
LACKING(set_para2, void *para)
LACKING(get_row, void **out)
LACKING(get_start_para, LONG *out)
LACKING(get_table, IUnknown **out)
LACKING(get_url, BSTR *out)
LACKING(set_url, BSTR url)
LACKING(add_subrange, LONG first, LONG last, LONG activate)
LACKING(build_up_math, LONG flags)
LACKING(delete_subrange, LONG first, LONG limit)
LACKING(find, ITextRange *range, LONG count, LONG flags, LONG *delta)
LACKING(get_drop_cap, LONG *line, LONG *position)
LACKING(get_inline_object, LONG *a, LONG *b, LONG *c, LONG *d, LONG *e, LONG *f, LONG *g, LONG *h, LONG *i)
LACKING(get_rect, LONG type, LONG *left, LONG *top, LONG *right, LONG *bottom, LONG *hit)
LACKING(insert_table, LONG columns, LONG rows, LONG autofit)
LACKING(linearize, LONG flags)
LACKING(set_drop_cap, LONG line, LONG position)
LACKING(set_inline_object, LONG a, LONG b, LONG c, LONG d, LONG e, LONG f, LONG g, LONG h)
LACKING(math_function_type, BSTR text, LONG *out)
LACKING(insert_image, LONG width, LONG height, LONG ascent, LONG type, BSTR text, IStream *stream)

static HRESULT STDMETHODCALLTYPE hex_to_unicode(ITextRange *iface)
{
	ALIVE(SELF(iface));
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE unicode_to_hex(ITextRange *iface)
{
	ALIVE(SELF(iface));
	return E_NOTIMPL;
}

