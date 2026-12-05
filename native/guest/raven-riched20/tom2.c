/* SPDX-License-Identifier: MIT */
#include "tom_private.h"

// Text object model 2. ITextRange2 extends the table of ITextSelection, and every range and the selection answer it with one table:
// what a selection answers, then the methods below in their documented order.

#define SELF(object) CONTAINING_RECORD((ITextRange *)(object), text_range, iface)
// A method no caller has needed yet says so once in the debug output, so the one to write next is known.
static void lacking(const char *name, LONG *told)
{
	if (InterlockedExchange(told, 1))
		return;
	char line[96];
	wsprintfA(line, "riched20: %s not implemented\n", name);
	OutputDebugStringA(line);
}

#define LACKING(name, ...) static HRESULT STDMETHODCALLTYPE name(ITextRange *iface, __VA_ARGS__) { static LONG told; ALIVE(SELF(iface)); lacking(#name, &told); return E_NOTIMPL; }

#define tomAllowFinalEOP 8

static void client_to_screen(re_editor *editor, POINT *point)
{
	if (editor->host)
		editor->host->lpVtbl->TxClientToScreen(editor->host, point);
	else if (editor->hwnd)
		ClientToScreen(editor->hwnd, point);
}

// Where a range's start (tomStart) or end is drawn, at its line's top, baseline or bottom as TA_ flags of the type ask; on the
// screen unless tomClientCoord asks for the client area.
HRESULT tom_point(text_range *range, LONG type, LONG *x, LONG *y)
{
	re_editor *editor = range->owner->editor;
	LONG start, end;
	tom_range_ends(range, &start, &end);
	LONG at = type & tomStart ? start : end;
	if (!editor->layout.count)
		re_layout_update(editor);
	POINT point;
	INT height;
	re_position(editor, at, FALSE, &point, &height);
	if ((type & TA_BASELINE) == TA_BASELINE && editor->layout.count)
		point.y += editor->layout.lines[re_line_at(&editor->layout, at, FALSE)].ascent;
	else if ((type & TA_BASELINE) == TA_BOTTOM)
		point.y += height;
	if (!(type & tomClientCoord))
		client_to_screen(editor, &point);
	*x = point.x;
	*y = point.y;
	return S_OK;
}

HRESULT tom_range_from_point(rich_ole *owner, LONG x, LONG y, LONG type, ITextRange **out)
{
	re_editor *editor = owner->editor;
	POINT point = {x, y};
	if (!(type & tomClientCoord)) {
		if (editor->host)
			editor->host->lpVtbl->TxScreenToClient(editor->host, &point);
		else if (editor->hwnd)
			ScreenToClient(editor->hwnd, &point);
	}
	if (!editor->layout.count)
		re_layout_update(editor);
	INT at = re_char_from_point(editor, point.x, point.y, NULL);
	return tom_range_create(owner, at, at, out);
}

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

// Fonts and paragraphs answer ITextFont2 and ITextPara2 with the same objects.
static HRESULT STDMETHODCALLTYPE get_font2(ITextRange *iface, ITextFont **out)
{
	return ITextRange_GetFont(iface, out);
}

static HRESULT STDMETHODCALLTYPE set_font2(ITextRange *iface, ITextFont *font)
{
	return ITextRange_SetFont(iface, font);
}

static HRESULT STDMETHODCALLTYPE get_para2(ITextRange *iface, ITextPara **out)
{
	return ITextRange_GetPara(iface, out);
}

static HRESULT STDMETHODCALLTYPE set_para2(ITextRange *iface, ITextPara *para)
{
	return ITextRange_SetPara(iface, para);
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

// The box from the top of the start's line to the bottom of the end's; a range over several lines spans the whole view.
static HRESULT STDMETHODCALLTYPE get_rect(ITextRange *iface, LONG type, LONG *left, LONG *top, LONG *right, LONG *bottom, LONG *hit)
{
	text_range *self = SELF(iface);
	ALIVE(self);
	if (!left || !top || !right || !bottom)
		return E_INVALIDARG;
	LONG flags = type & tomClientCoord, end_x, end_top;
	tom_point(self, tomStart | TA_TOP | flags, left, top);
	tom_point(self, TA_TOP | flags, &end_x, &end_top);
	tom_point(self, TA_BOTTOM | flags, right, bottom);
	if (end_top != *top) {
		RECT view;
		re_view_rect(self->owner->editor, &view);
		POINT sides[2] = {{view.left, view.top}, {view.right, view.top}};
		if (!flags) {
			client_to_screen(self->owner->editor, &sides[0]);
			client_to_screen(self->owner->editor, &sides[1]);
		}
		*left = sides[0].x;
		*right = sides[1].x;
	}
	if (hit)
		*hit = 0;
	return S_OK;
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
LACKING(get_formatted2, ITextRange **out)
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

static const void *const range2_methods[] = {
	get_cch, get_cells, get_column, get_count, get_duplicate2, get_font2, set_font2, get_formatted2, set_formatted2, get_gravity,
	set_gravity, get_para2, set_para2, get_row, get_start_para, get_table, get_url, set_url, add_subrange, build_up_math,
	delete_subrange, find, get_char2, get_drop_cap, get_inline_object, get_property, get_rect, get_subrange, get_text2,
	hex_to_unicode, insert_table, linearize, set_active_subrange, set_drop_cap, set_property, set_text2, unicode_to_hex,
	set_inline_object, math_function_type, insert_image,
};

static const void *range2_table[TOM_SELECTION_SLOTS + ARRAYSIZE(range2_methods)];

static BOOL CALLBACK build_range2(INIT_ONCE *once, void *parameter, void **context)
{
	(void)once; (void)parameter; (void)context;
	memcpy(range2_table, tom_selection_table, TOM_SELECTION_SLOTS * sizeof(void *));
	memcpy(range2_table + TOM_SELECTION_SLOTS, range2_methods, sizeof(range2_methods));
	return TRUE;
}

const void *tom_range2_table(void)
{
	static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
	InitOnceExecuteOnce(&once, build_range2, NULL, NULL);
	return range2_table;
}

// ---- ITextDocument2, after what ITextDocument answers ----

#define DOC(object) CONTAINING_RECORD((ITextDocument *)(object), rich_ole, document)
#define DOC_ALIVE(self) do { if (!(self)->editor) return CO_E_RELEASED; } while (0)
#define DOC_LACKING(name, ...) static HRESULT STDMETHODCALLTYPE name(ITextDocument *iface, __VA_ARGS__) { static LONG told; DOC_ALIVE(DOC(iface)); lacking(#name, &told); return E_NOTIMPL; }
#define DOC_GET(get, field) \
	static HRESULT STDMETHODCALLTYPE get(ITextDocument *iface, LONG *out) \
	{ DOC_ALIVE(DOC(iface)); if (!out) return E_INVALIDARG; *out = DOC(iface)->field; return S_OK; }
#define DOC_VALUE(get, set, field) \
	DOC_GET(get, field) \
	static HRESULT STDMETHODCALLTYPE set(ITextDocument *iface, LONG value) { DOC_ALIVE(DOC(iface)); DOC(iface)->field = value; return S_OK; }

DOC_VALUE(doc_get_caret_type, doc_set_caret_type, caret_type)
DOC_VALUE(doc_get_notification_mode, doc_set_notification_mode, notification_mode)

static HRESULT STDMETHODCALLTYPE doc_selection2(ITextDocument *iface, ITextSelection **out)
{
	return ITextDocument_GetSelection(iface, out);
}

// Which end is active does not matter to a range, only where it lies.
static HRESULT STDMETHODCALLTYPE doc_range2(ITextDocument *iface, LONG active, LONG anchor, ITextRange **out)
{
	return ITextDocument_Range(iface, active < anchor ? active : anchor, active < anchor ? anchor : active, out);
}

static HRESULT STDMETHODCALLTYPE doc_range_from_point2(ITextDocument *iface, LONG x, LONG y, LONG type, ITextRange **out)
{
	rich_ole *self = DOC(iface);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	DOC_ALIVE(self);
	return tom_range_from_point(self, x, y, type, out);
}

static HRESULT STDMETHODCALLTYPE doc_east_asian_flags(ITextDocument *iface, LONG *out)
{
	DOC_ALIVE(DOC(iface));
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE doc_generator(ITextDocument *iface, BSTR *out)
{
	DOC_ALIVE(DOC(iface));
	if (!out)
		return E_INVALIDARG;
	*out = SysAllocString(L"Raven rich edit");
	return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE doc_window(ITextDocument *iface, LONG *out)
{
	DOC_ALIVE(DOC(iface));
	if (!out)
		return E_INVALIDARG;
	*out = (LONG)(LONG_PTR)DOC(iface)->editor->hwnd;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE doc_quiet(ITextDocument *iface, LONG value)
{
	(void)value;
	DOC_ALIVE(DOC(iface));
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE doc_quiet_void(ITextDocument *iface)
{
	DOC_ALIVE(DOC(iface));
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE doc_beep(ITextDocument *iface)
{
	DOC_ALIVE(DOC(iface));
	MessageBeep(MB_OK);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE doc_get_property(ITextDocument *iface, LONG type, LONG *out)
{
	(void)type;
	DOC_ALIVE(DOC(iface));
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE doc_set_property(ITextDocument *iface, LONG type, LONG value)
{
	(void)type; (void)value;
	DOC_ALIVE(DOC(iface));
	return E_INVALIDARG;
}

DOC_GET(doc_get_typography, typography)

static HRESULT STDMETHODCALLTYPE doc_set_typography(ITextDocument *iface, LONG options, LONG mask)
{
	DOC_ALIVE(DOC(iface));
	DOC(iface)->typography = (DOC(iface)->typography & ~mask) | (options & mask);
	return S_OK;
}

// The version of the text object model, as Windows 8's rich edit gives it.
static HRESULT STDMETHODCALLTYPE doc_version(ITextDocument *iface, LONG *out)
{
	DOC_ALIVE(DOC(iface));
	if (!out)
		return E_INVALIDARG;
	*out = 0x08000000;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE doc_check_limit(ITextDocument *iface, LONG count, LONG *exceed)
{
	DOC_ALIVE(DOC(iface));
	if (!exceed)
		return E_INVALIDARG;
	re_editor *editor = DOC(iface)->editor;
	LONG over = editor->doc.length - 1 + count - editor->limit;
	*exceed = over > 0 ? over : 0;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE doc_client_rect(ITextDocument *iface, LONG type, LONG *left, LONG *top, LONG *right, LONG *bottom)
{
	DOC_ALIVE(DOC(iface));
	if (!left || !top || !right || !bottom)
		return E_INVALIDARG;
	re_editor *editor = DOC(iface)->editor;
	RECT view;
	re_view_rect(editor, &view);
	POINT corners[2] = {{view.left, view.top}, {view.right, view.bottom}};
	if (!(type & tomClientCoord)) {
		client_to_screen(editor, &corners[0]);
		client_to_screen(editor, &corners[1]);
	}
	*left = corners[0].x;
	*top = corners[0].y;
	*right = corners[1].x;
	*bottom = corners[1].y;
	return S_OK;
}

DOC_LACKING(doc_displays, IUnknown **out)
DOC_LACKING(doc_get_font, void **out)
DOC_LACKING(doc_set_font, void *font)
DOC_LACKING(doc_get_para, void **out)
DOC_LACKING(doc_set_para, void *para)
DOC_LACKING(doc_story_ranges2, IUnknown **out)
DOC_LACKING(doc_attach_filter, IUnknown *filter)
DOC_LACKING(doc_call_manager, IUnknown **out)
DOC_LACKING(doc_effect_color, LONG index, COLORREF *out)
DOC_LACKING(doc_imm_context, LONG *out)
DOC_LACKING(doc_preferred_font, LONG at, LONG page, LONG option, LONG current_page, LONG current_size, BSTR *name, LONG *family, LONG *size)
DOC_LACKING(doc_strings, IUnknown **out)
DOC_LACKING(doc_release_call_manager, IUnknown *manager)
DOC_LACKING(doc_release_imm_context, LONG context)
DOC_LACKING(doc_set_effect_color, LONG index, LONG value)
DOC_LACKING(doc_math_properties, LONG *out)
DOC_LACKING(doc_set_math_properties, LONG options, LONG mask)
DOC_LACKING(doc_active_story, IUnknown **out)
DOC_LACKING(doc_set_active_story, IUnknown *story)
DOC_LACKING(doc_main_story, IUnknown **out)
DOC_LACKING(doc_new_story, IUnknown **out)
DOC_LACKING(doc_story, LONG index, IUnknown **out)

static const void *const document2_methods[] = {
	doc_get_caret_type, doc_set_caret_type, doc_displays, doc_get_font, doc_set_font, doc_get_para, doc_set_para, doc_east_asian_flags,
	doc_generator, doc_quiet, doc_get_notification_mode, doc_set_notification_mode, doc_selection2, doc_story_ranges2,
	doc_get_typography, doc_version, doc_window, doc_attach_filter, doc_check_limit, doc_call_manager, doc_client_rect,
	doc_effect_color, doc_imm_context, doc_preferred_font, doc_get_property, doc_strings, doc_quiet, doc_range2,
	doc_range_from_point2, doc_release_call_manager, doc_release_imm_context, doc_set_effect_color, doc_set_property,
	doc_set_typography, doc_beep, doc_quiet, doc_quiet_void, doc_math_properties, doc_set_math_properties, doc_active_story,
	doc_set_active_story, doc_main_story, doc_new_story, doc_story,
};

static const void *document2_table[sizeof(ITextDocumentVtbl) / sizeof(void *) + ARRAYSIZE(document2_methods)];

static BOOL CALLBACK build_document2(INIT_ONCE *once, void *parameter, void **context)
{
	(void)once; (void)parameter; (void)context;
	memcpy(document2_table, &tom_document_vtbl, sizeof(ITextDocumentVtbl));
	memcpy(document2_table + sizeof(ITextDocumentVtbl) / sizeof(void *), document2_methods, sizeof(document2_methods));
	return TRUE;
}

const void *tom_document2_table(void)
{
	static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
	InitOnceExecuteOnce(&once, build_document2, NULL, NULL);
	return document2_table;
}
