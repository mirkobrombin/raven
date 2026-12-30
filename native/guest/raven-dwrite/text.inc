/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* ---- text formats, text layouts and the GDI bitmap render target ----
 *
 * A text format keeps the font and paragraph settings. A text layout breaks a string into lines, measures them with the design metrics
 * of the faces and draws each line as glyph runs through the program's own text renderer, which is how Windows draws. The layout is
 * computed again whenever something it depends on changed. A bitmap render target is a memory device context whose bitmap receives the
 * glyph runs composed from the host's glyph textures. */

typedef struct {
	IDWriteFontFace *face;
	float size;
	UINT32 start, length, glyph_count;
	UINT16 *glyphs, *cluster_map;
	FLOAT *advances;
	float width, ascent, descent, gap;
	/* Below the baseline, in DIPs. */
	float underline, underline_thickness, strike, strike_thickness;
	IDWriteInlineObject *inline_object;
} TextRun;

/* A range of the text an inline object stands for: the program measures and draws it, the characters are not shown. */
typedef struct {
	IDWriteInlineObject *object;
	UINT32 start, length;
	/* What the object last said of its size. */
	DWRITE_INLINE_OBJECT_METRICS size;
} InlineSpan;

typedef struct {
	UINT32 start, length, newline, trailing;
	float width, height, baseline;
	TextRun *runs;
	UINT32 run_count;
	/* A line too wide for the layout shows its characters up to `cut` and from `resumed`, with the trimming sign between them. */
	BOOL trimmed;
	UINT32 cut, resumed;
} TextLine;

typedef struct {
	const IDWriteTextLayoutVtbl *vtbl;
	LONG refs;
	WCHAR *text, *family, *locale;
	UINT32 length;
	float *sizes;
	UINT32 *weights, *styles;
	WCHAR **families;
	/* Whether each character is underlined or struck through, and what the program gave to draw it with. */
	BYTE *decorations;
	IUnknown **effects;
	/* The font each character is shown with when its own has no glyph for it, or when the program gave the fonts to choose from. */
	IDWriteFontFace **stand_ins;
	float *stand_in_scales;
	DWRITE_FONT_STRETCH stretch;
	DWRITE_TEXT_ALIGNMENT alignment;
	DWRITE_PARAGRAPH_ALIGNMENT paragraph;
	DWRITE_WORD_WRAPPING wrapping;
	DWRITE_READING_DIRECTION reading;
	DWRITE_FLOW_DIRECTION flow;
	float tab, max_width, max_height, ppd, line_spacing, line_baseline;
	DWRITE_LINE_SPACING_METHOD spacing_method;
	DWRITE_TRIMMING trimming;
	IDWriteInlineObject *sign;
	BOOL gdi_compatible, natural, is_layout, dirty;
	TextLine *lines;
	UINT32 line_count;
	float total_height, widest, widest_with_space;
	/* IDWriteTextFormat1: kept and answered back; lines break and glyphs fall back the same whatever they say. */
	DWRITE_VERTICAL_GLYPH_ORIENTATION vertical_orientation;
	DWRITE_OPTICAL_ALIGNMENT optical;
	BOOL last_line_unwrapped;
	IDWriteFontFallback *fallback;
	/* IDWriteTextLayout1: for the whole text, whichever range they were set on. Spacing widens each glyph's advance. */
	BOOL pair_kerning;
	float leading_spacing, trailing_spacing, minimum_advance;
	InlineSpan *spans;
	UINT32 span_count;
	/* IDWriteTextFormat2 and 3: the parts of the line spacing the older form has no place for, and the font axis values asked for,
	   which only variable fonts would use. */
	float leading_before;
	DWRITE_FONT_LINE_GAP_USAGE gap_usage;
	DWRITE_FONT_AXIS_VALUE *axes;
	UINT32 axis_count;
	DWRITE_AUTOMATIC_FONT_AXES automatic_axes;
	/* A layout is a text format of the newer kinds too, through a second interface: the layout's own table goes on past the methods
	   of IDWriteTextFormat with those of IDWriteTextLayout, where a format's goes on with IDWriteTextFormat1's. */
	const void *format_face;
} TextLayout;

static void *Format_face_table_[IDWriteTextFormat_methods + 15];
static TextLayout *layout_of(const void *self)
{
	return *(void *const *)self == (void *)Format_face_table_ ? (TextLayout *)((char *)self - offsetof(TextLayout, format_face)) : (TextLayout *)self;
}
#define LAYOUT_OF(self) layout_of(self)

static void free_run(TextRun *run)
{
	if (run->face)
		IDWriteFontFace_Release(run->face);
	FREE(run->glyphs);
	FREE(run->cluster_map);
	FREE(run->advances);
}

static void free_lines(TextLayout *layout)
{
	UINT32 line, run;
	for (line = 0; line < layout->line_count; ++line) {
		for (run = 0; run < layout->lines[line].run_count; ++run)
			free_run(&layout->lines[line].runs[run]);
		FREE(layout->lines[line].runs);
	}
	FREE(layout->lines);
	layout->lines = NULL;
	layout->line_count = 0;
}

static BOOL is_ideograph(WCHAR c)
{
	return (c >= 0x2e80 && c <= 0x9fff) || (c >= 0xac00 && c <= 0xd7af) || (c >= 0xf900 && c <= 0xfaff) || (c >= 0xff00 && c <= 0xffef);
}

static BOOL is_space(WCHAR c) { return c == ' ' || c == '\t' || c == 0x3000 || c == 0x2002 || c == 0x2003 || c == 0x2009; }

static BOOL is_newline(WCHAR c) { return c == '\n' || c == '\r' || c == 0x0b || c == 0x0c || c == 0x85 || c == 0x2028 || c == 0x2029; }

/* Whether a line may, must or may not end between two neighbouring characters. A program's object stands in the text as U+FFFC. */
static DWRITE_BREAK_CONDITION break_between(WCHAR c, WCHAR next)
{
	if (c == '\r' && next == '\n')
		return DWRITE_BREAK_CONDITION_MAY_NOT_BREAK;
	if (is_newline(c))
		return DWRITE_BREAK_CONDITION_MUST_BREAK;
	if (is_space(next) || is_newline(next) || c == 0xa0 || next == 0xa0 || c == 0x2060 || next == 0x2060)
		return DWRITE_BREAK_CONDITION_MAY_NOT_BREAK;
	if (is_space(c) || c == '-' || c == 0xad || c == 0x200b || is_ideograph(c) || is_ideograph(next) || c == 0xfffc || next == 0xfffc)
		return DWRITE_BREAK_CONDITION_CAN_BREAK;
	return DWRITE_BREAK_CONDITION_MAY_NOT_BREAK;
}

static HRESULT STDMETHODCALLTYPE tl_query(IDWriteTextLayout *self, REFIID iid, void **out)
{
	TextLayout *layout = LAYOUT_OF(self);
	void *found = NULL;
	if (!out)
		return E_POINTER;
	if (same_guid(iid, &IID_IUnknown) || same_guid(iid, &IID_IDWriteTextFormat))
		found = layout;
	else if (layout->is_layout && (same_guid(iid, &IID_IDWriteTextLayout) || same_guid(iid, &IID_IDWriteTextLayout1) ||
		same_guid(iid, &IID_IDWriteTextLayout2) || same_guid(iid, &IID_IDWriteTextLayout3) || same_guid(iid, &IID_IDWriteTextLayout4)))
		found = layout;
	else if (same_guid(iid, &IID_IDWriteTextFormat1) || same_guid(iid, &IID_IDWriteTextFormat2) || same_guid(iid, &IID_IDWriteTextFormat3))
		found = layout->is_layout ? (void *)&layout->format_face : (void *)layout;
	if (found) {
		InterlockedIncrement(&layout->refs);
		*out = found;
		return S_OK;
	}
	*out = NULL;
	return no_interface(iid);
}
static ULONG STDMETHODCALLTYPE tl_add_ref(IDWriteTextLayout *self) { return (ULONG)InterlockedIncrement(&LAYOUT_OF(self)->refs); }
static void drop_stand_ins(TextLayout *layout)
{
	UINT32 index;
	for (index = 0; index < layout->length; ++index) {
		if (layout->stand_ins[index])
			IDWriteFontFace_Release(layout->stand_ins[index]);
		layout->stand_ins[index] = NULL;
	}
}

static ULONG STDMETHODCALLTYPE tl_release(IDWriteTextLayout *self)
{
	TextLayout *layout = LAYOUT_OF(self);
	LONG refs = InterlockedDecrement(&layout->refs);
	if (!refs) {
		UINT32 index;
		free_lines(layout);
		for (index = 0; index < layout->span_count; ++index)
			IDWriteInlineObject_Release(layout->spans[index].object);
		FREE(layout->spans);
		FREE(layout->axes);
		if (layout->sign)
			IDWriteInlineObject_Release(layout->sign);
		if (layout->fallback)
			IDWriteFontFallback_Release(layout->fallback);
		if (layout->families)
			for (index = 0; index < layout->length; ++index)
				FREE(layout->families[index]);
		for (index = 0; layout->effects && index < layout->length; ++index)
			if (layout->effects[index])
				IUnknown_Release(layout->effects[index]);
		if (layout->stand_ins)
			drop_stand_ins(layout);
		FREE(layout->stand_ins);
		FREE(layout->stand_in_scales);
		FREE(layout->effects);
		FREE(layout->decorations);
		FREE(layout->families);
		FREE(layout->text);
		FREE(layout->family);
		FREE(layout->locale);
		FREE(layout->sizes);
		FREE(layout->weights);
		FREE(layout->styles);
		FREE(layout);
	}
	return (ULONG)refs;
}

/* Format settings: the setters mark the layout dirty. */
static HRESULT STDMETHODCALLTYPE tl_set_alignment(IDWriteTextLayout *self, DWRITE_TEXT_ALIGNMENT value) { LAYOUT_OF(self)->alignment = value; return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_paragraph(IDWriteTextLayout *self, DWRITE_PARAGRAPH_ALIGNMENT value) { LAYOUT_OF(self)->paragraph = value; return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_wrapping(IDWriteTextLayout *self, DWRITE_WORD_WRAPPING value) { LAYOUT_OF(self)->wrapping = value; LAYOUT_OF(self)->dirty = TRUE; return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_reading(IDWriteTextLayout *self, DWRITE_READING_DIRECTION value) { LAYOUT_OF(self)->reading = value; return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_flow(IDWriteTextLayout *self, DWRITE_FLOW_DIRECTION value) { LAYOUT_OF(self)->flow = value; return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_tab(IDWriteTextLayout *self, FLOAT value) { LAYOUT_OF(self)->tab = value; LAYOUT_OF(self)->dirty = TRUE; return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_trimming(IDWriteTextLayout *self, const DWRITE_TRIMMING *value, IDWriteInlineObject *sign)
{
	TextLayout *layout = LAYOUT_OF(self);
	if (!value)
		return E_INVALIDARG;
	if (sign)
		IDWriteInlineObject_AddRef(sign);
	if (layout->sign)
		IDWriteInlineObject_Release(layout->sign);
	layout->sign = sign;
	layout->trimming = *value;
	layout->dirty = TRUE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_set_line_spacing(IDWriteTextLayout *self, DWRITE_LINE_SPACING_METHOD method, FLOAT spacing, FLOAT baseline)
{
	LAYOUT_OF(self)->spacing_method = method;
	LAYOUT_OF(self)->line_spacing = spacing;
	LAYOUT_OF(self)->line_baseline = baseline;
	LAYOUT_OF(self)->dirty = TRUE;
	return S_OK;
}
static DWRITE_TEXT_ALIGNMENT STDMETHODCALLTYPE tl_get_alignment(IDWriteTextLayout *self) { return LAYOUT_OF(self)->alignment; }
static DWRITE_PARAGRAPH_ALIGNMENT STDMETHODCALLTYPE tl_get_paragraph(IDWriteTextLayout *self) { return LAYOUT_OF(self)->paragraph; }
static DWRITE_WORD_WRAPPING STDMETHODCALLTYPE tl_get_wrapping(IDWriteTextLayout *self) { return LAYOUT_OF(self)->wrapping; }
static DWRITE_READING_DIRECTION STDMETHODCALLTYPE tl_get_reading(IDWriteTextLayout *self) { return LAYOUT_OF(self)->reading; }
static DWRITE_FLOW_DIRECTION STDMETHODCALLTYPE tl_get_flow(IDWriteTextLayout *self) { return LAYOUT_OF(self)->flow; }
static FLOAT STDMETHODCALLTYPE tl_get_tab(IDWriteTextLayout *self) { return LAYOUT_OF(self)->tab; }
static HRESULT STDMETHODCALLTYPE tl_get_trimming(IDWriteTextLayout *self, DWRITE_TRIMMING *value, IDWriteInlineObject **sign)
{
	*value = LAYOUT_OF(self)->trimming;
	if (sign && (*sign = LAYOUT_OF(self)->sign))
		IDWriteInlineObject_AddRef(*sign);
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_get_line_spacing(IDWriteTextLayout *self, DWRITE_LINE_SPACING_METHOD *method, FLOAT *spacing, FLOAT *baseline)
{
	*method = LAYOUT_OF(self)->spacing_method;
	*spacing = LAYOUT_OF(self)->line_spacing;
	*baseline = LAYOUT_OF(self)->line_baseline;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_format_collection(IDWriteTextLayout *self, IDWriteFontCollection **collection)
{
	*collection = get_collection();
	return S_OK;
}
static UINT32 STDMETHODCALLTYPE tl_format_family_length(IDWriteTextLayout *self) { return (UINT32)wlen(LAYOUT_OF(self)->family); }
static HRESULT STDMETHODCALLTYPE tl_format_family(IDWriteTextLayout *self, WCHAR *name, UINT32 size)
{
	size_t length = wlen(LAYOUT_OF(self)->family);
	if (size <= length)
		return E_NOT_SUFFICIENT_BUFFER;
	memcpy(name, LAYOUT_OF(self)->family, (length + 1) * sizeof(WCHAR));
	return S_OK;
}
/* The first slot holds the format's own settings, also when there is no text. */
static DWRITE_FONT_WEIGHT STDMETHODCALLTYPE tl_format_weight(IDWriteTextLayout *self) { return (DWRITE_FONT_WEIGHT)LAYOUT_OF(self)->weights[0]; }
static DWRITE_FONT_STYLE STDMETHODCALLTYPE tl_format_style(IDWriteTextLayout *self) { return (DWRITE_FONT_STYLE)LAYOUT_OF(self)->styles[0]; }
static DWRITE_FONT_STRETCH STDMETHODCALLTYPE tl_format_stretch(IDWriteTextLayout *self) { return LAYOUT_OF(self)->stretch; }
static FLOAT STDMETHODCALLTYPE tl_format_size(IDWriteTextLayout *self) { return LAYOUT_OF(self)->sizes[0]; }
static UINT32 STDMETHODCALLTYPE tl_format_locale_length(IDWriteTextLayout *self) { return (UINT32)wlen(LAYOUT_OF(self)->locale); }
static HRESULT STDMETHODCALLTYPE tl_format_locale(IDWriteTextLayout *self, WCHAR *name, UINT32 size)
{
	size_t length = wlen(LAYOUT_OF(self)->locale);
	if (size <= length)
		return E_NOT_SUFFICIENT_BUFFER;
	memcpy(name, LAYOUT_OF(self)->locale, (length + 1) * sizeof(WCHAR));
	return S_OK;
}

/* Layout settings. */
static HRESULT STDMETHODCALLTYPE tl_set_max_width(IDWriteTextLayout *self, FLOAT value) { LAYOUT_OF(self)->max_width = value; LAYOUT_OF(self)->dirty = TRUE; return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_max_height(IDWriteTextLayout *self, FLOAT value) { LAYOUT_OF(self)->max_height = value; return S_OK; }
static FLOAT STDMETHODCALLTYPE tl_get_max_width(IDWriteTextLayout *self) { return LAYOUT_OF(self)->max_width; }
static FLOAT STDMETHODCALLTYPE tl_get_max_height(IDWriteTextLayout *self) { return LAYOUT_OF(self)->max_height; }
static HRESULT STDMETHODCALLTYPE tl_set_collection(IDWriteTextLayout *self, IDWriteFontCollection *collection, DWRITE_TEXT_RANGE range) { return S_OK; }

static void clamp_range(const TextLayout *layout, DWRITE_TEXT_RANGE *range)
{
	if (range->startPosition > layout->length)
		range->startPosition = layout->length;
	if (range->length > layout->length - range->startPosition)
		range->length = layout->length - range->startPosition;
}
static HRESULT STDMETHODCALLTYPE tl_set_family(IDWriteTextLayout *self, const WCHAR *name, DWRITE_TEXT_RANGE range)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 index;
	clamp_range(layout, &range);
	for (index = range.startPosition; index < range.startPosition + range.length; ++index) {
		FREE(layout->families[index]);
		layout->families[index] = wdup(name);
	}
	layout->dirty = TRUE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_set_weight(IDWriteTextLayout *self, DWRITE_FONT_WEIGHT value, DWRITE_TEXT_RANGE range)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 index;
	clamp_range(layout, &range);
	for (index = range.startPosition; index < range.startPosition + range.length; ++index)
		layout->weights[index] = value;
	layout->dirty = TRUE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_set_style(IDWriteTextLayout *self, DWRITE_FONT_STYLE value, DWRITE_TEXT_RANGE range)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 index;
	clamp_range(layout, &range);
	for (index = range.startPosition; index < range.startPosition + range.length; ++index)
		layout->styles[index] = value;
	layout->dirty = TRUE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_set_stretch(IDWriteTextLayout *self, DWRITE_FONT_STRETCH value, DWRITE_TEXT_RANGE range) { LAYOUT_OF(self)->stretch = value; LAYOUT_OF(self)->dirty = TRUE; return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_size(IDWriteTextLayout *self, FLOAT value, DWRITE_TEXT_RANGE range)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 index;
	clamp_range(layout, &range);
	for (index = range.startPosition; index < range.startPosition + range.length; ++index)
		layout->sizes[index] = value;
	layout->dirty = TRUE;
	return S_OK;
}
enum { UNDERLINED = 1, STRUCK = 2 };
static HRESULT decorate(TextLayout *layout, BYTE decoration, BOOL value, DWRITE_TEXT_RANGE range)
{
	UINT32 index;
	clamp_range(layout, &range);
	for (index = range.startPosition; index < range.startPosition + range.length; ++index)
		layout->decorations[index] = (BYTE)(value ? layout->decorations[index] | decoration : layout->decorations[index] & ~decoration);
	layout->dirty = TRUE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_set_underline(IDWriteTextLayout *self, WINBOOL value, DWRITE_TEXT_RANGE range)
{
	return decorate(LAYOUT_OF(self), UNDERLINED, value, range);
}
static HRESULT STDMETHODCALLTYPE tl_set_strikethrough(IDWriteTextLayout *self, WINBOOL value, DWRITE_TEXT_RANGE range)
{
	return decorate(LAYOUT_OF(self), STRUCK, value, range);
}
static HRESULT STDMETHODCALLTYPE tl_set_effect(IDWriteTextLayout *self, IUnknown *effect, DWRITE_TEXT_RANGE range)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 index;
	clamp_range(layout, &range);
	for (index = range.startPosition; index < range.startPosition + range.length; ++index) {
		if (effect)
			IUnknown_AddRef(effect);
		if (layout->effects[index])
			IUnknown_Release(layout->effects[index]);
		layout->effects[index] = effect;
	}
	layout->dirty = TRUE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_set_locale(IDWriteTextLayout *self, const WCHAR *name, DWRITE_TEXT_RANGE range) { return S_OK; }

static const WCHAR *family_at(const TextLayout *layout, UINT32 position) { return layout->families[position] ? layout->families[position] : layout->family; }
static const InlineSpan *span_at(const TextLayout *layout, UINT32 position)
{
	UINT32 index;
	for (index = 0; index < layout->span_count; ++index)
		if (position >= layout->spans[index].start && position - layout->spans[index].start < layout->spans[index].length)
			return &layout->spans[index];
	return NULL;
}

static BOOL same_settings(const TextLayout *layout, UINT32 one, UINT32 other)
{
	return layout->sizes[one] == layout->sizes[other] && layout->weights[one] == layout->weights[other] && layout->styles[one] == layout->styles[other] &&
		layout->stand_ins[one] == layout->stand_ins[other] && layout->decorations[one] == layout->decorations[other] && layout->effects[one] == layout->effects[other] &&
		(family_at(layout, one) == family_at(layout, other) || wequal_fold(family_at(layout, one), family_at(layout, other))) &&
		span_at(layout, one) == span_at(layout, other);
}

/* Per-position getters report the value at the position and the range whose settings are all the same. */
static HRESULT position_range(TextLayout *layout, UINT32 position, DWRITE_TEXT_RANGE *range)
{
	if (position >= layout->length)
		return E_INVALIDARG;
	if (range) {
		UINT32 first = position, end = position + 1;
		while (first && same_settings(layout, first - 1, position))
			--first;
		while (end < layout->length && same_settings(layout, position, end))
			++end;
		range->startPosition = first;
		range->length = end - first;
	}
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_get_weight_at(IDWriteTextLayout *self, UINT32 position, DWRITE_FONT_WEIGHT *value, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	if (SUCCEEDED(result))
		*value = (DWRITE_FONT_WEIGHT)LAYOUT_OF(self)->weights[position];
	return result;
}
static HRESULT STDMETHODCALLTYPE tl_get_style_at(IDWriteTextLayout *self, UINT32 position, DWRITE_FONT_STYLE *value, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	if (SUCCEEDED(result))
		*value = (DWRITE_FONT_STYLE)LAYOUT_OF(self)->styles[position];
	return result;
}
static HRESULT STDMETHODCALLTYPE tl_get_stretch_at(IDWriteTextLayout *self, UINT32 position, DWRITE_FONT_STRETCH *value, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	if (SUCCEEDED(result))
		*value = LAYOUT_OF(self)->stretch;
	return result;
}
static HRESULT STDMETHODCALLTYPE tl_get_size_at(IDWriteTextLayout *self, UINT32 position, FLOAT *value, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	if (SUCCEEDED(result))
		*value = LAYOUT_OF(self)->sizes[position];
	return result;
}
static HRESULT STDMETHODCALLTYPE tl_get_collection_at(IDWriteTextLayout *self, UINT32 position, IDWriteFontCollection **collection, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	if (SUCCEEDED(result))
		*collection = get_collection();
	return result;
}
static HRESULT STDMETHODCALLTYPE tl_get_family_length_at(IDWriteTextLayout *self, UINT32 position, UINT32 *length, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	if (SUCCEEDED(result))
		*length = (UINT32)wlen(family_at(LAYOUT_OF(self), position));
	return result;
}
static HRESULT STDMETHODCALLTYPE tl_get_family_at(IDWriteTextLayout *self, UINT32 position, WCHAR *name, UINT32 size, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	const WCHAR *family;
	size_t length;
	if (FAILED(result))
		return result;
	family = family_at(LAYOUT_OF(self), position);
	length = wlen(family);
	if (size <= length)
		return E_NOT_SUFFICIENT_BUFFER;
	memcpy(name, family, (length + 1) * sizeof(WCHAR));
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_get_underline_at(IDWriteTextLayout *self, UINT32 position, WINBOOL *value, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	if (SUCCEEDED(result))
		*value = (LAYOUT_OF(self)->decorations[position] & UNDERLINED) != 0;
	return result;
}
static HRESULT STDMETHODCALLTYPE tl_get_strikethrough_at(IDWriteTextLayout *self, UINT32 position, WINBOOL *value, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	if (SUCCEEDED(result))
		*value = (LAYOUT_OF(self)->decorations[position] & STRUCK) != 0;
	return result;
}
static HRESULT STDMETHODCALLTYPE tl_get_effect_at(IDWriteTextLayout *self, UINT32 position, IUnknown **effect, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	if (SUCCEEDED(result))
		if ((*effect = LAYOUT_OF(self)->effects[position]))
			IUnknown_AddRef(*effect);
	return result;
}
static HRESULT STDMETHODCALLTYPE tl_get_locale_length_at(IDWriteTextLayout *self, UINT32 position, UINT32 *length, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	if (SUCCEEDED(result))
		*length = (UINT32)wlen(LAYOUT_OF(self)->locale);
	return result;
}
static HRESULT STDMETHODCALLTYPE tl_get_locale_at(IDWriteTextLayout *self, UINT32 position, WCHAR *name, UINT32 size, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	size_t length = wlen(LAYOUT_OF(self)->locale);
	if (FAILED(result))
		return result;
	if (size <= length)
		return E_NOT_SUFFICIENT_BUFFER;
	memcpy(name, LAYOUT_OF(self)->locale, (length + 1) * sizeof(WCHAR));
	return S_OK;
}

/* The face for one run's font settings, from the system collection with the default family as the fallback. */
static IDWriteFontFace *face_for(const WCHAR *family_name, DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STRETCH stretch, DWRITE_FONT_STYLE style)
{
	FamilyEntry *family;
	FontEntry *entry;
	IDWriteFont *font;
	IDWriteFontFace *face = NULL;
	ensure_system();
	family = find_family(family_name);
	if (!family)
		family = find_family(default_family);
	if (!family && family_count)
		family = &families[0];
	if (!family)
		return NULL;
	entry = best_match(family, weight, stretch, style);
	if (!entry)
		return NULL;
	font = make_font(entry, family);
	if (!font)
		return NULL;
	if (FAILED(IDWriteFont_CreateFontFace(font, &face)))
		face = NULL;
	IDWriteFont_Release(font);
	return face;
}

static float round_float(float value) { return (float)(int)(value + (value < 0 ? -0.5f : 0.5f)); }

/* Direction marks and other format controls are never seen and take no room. */
static BOOL format_control(UINT32 code)
{
	return code == 0xad || (code >= 0x200b && code <= 0x200f) || (code >= 0x202a && code <= 0x202e) || (code >= 0x2060 && code <= 0x2064) || code == 0xfeff;
}

/* Builds a run of the characters [start, end) that share their font settings: glyphs, advances and the font's vertical metrics. */
static BOOL build_run(TextLayout *layout, UINT32 start, UINT32 end, TextRun *run)
{
	DWRITE_FONT_METRICS metrics;
	UINT32 position, count = 0;
	UINT32 *codepoints;
	BYTE *silent;
	const InlineSpan *span;
	memset(run, 0, sizeof(*run));
	run->start = start;
	run->length = end - start;
	run->size = layout->sizes[start];
	if ((run->face = layout->stand_ins[start])) {
		IDWriteFontFace_AddRef(run->face);
		run->size *= layout->stand_in_scales[start];
	} else
		run->face = face_for(family_at(layout, start), (DWRITE_FONT_WEIGHT)layout->weights[start], layout->stretch, (DWRITE_FONT_STYLE)layout->styles[start]);
	if (!run->face)
		return FALSE;
	if ((span = span_at(layout, start))) {
		const DWRITE_INLINE_OBJECT_METRICS object_metrics = span->size;
		UINT32 index;
		run->glyphs = ALLOC((end - start) * sizeof(UINT16));
		run->cluster_map = ALLOC((end - start) * sizeof(UINT16));
		run->advances = ALLOC((end - start) * sizeof(FLOAT));
		if (!run->glyphs || !run->cluster_map || !run->advances)
			return FALSE;
		for (index = 0; index < end - start; ++index) {
			run->glyphs[index] = 0;
			run->cluster_map[index] = 0;
			run->advances[index] = 0;
		}
		/* The object's width belongs to its first character. */
		if (start == span->start)
			run->advances[0] = run->width = object_metrics.width;
		run->glyph_count = 1;
		run->ascent = object_metrics.baseline;
		run->descent = object_metrics.height - object_metrics.baseline;
		run->inline_object = span->object;
		return TRUE;
	}
	codepoints = ALLOC((end - start) * sizeof(UINT32));
	silent = ALLOC(end - start);
	run->glyphs = ALLOC((end - start) * sizeof(UINT16));
	run->cluster_map = ALLOC((end - start) * sizeof(UINT16));
	run->advances = ALLOC((end - start) * sizeof(FLOAT));
	if (!codepoints || !silent || !run->glyphs || !run->cluster_map || !run->advances) {
		FREE(codepoints);
		FREE(silent);
		return FALSE;
	}
	for (position = start; position < end;) {
		UINT32 units = 1, code = layout->text[position];
		if (code >= 0xd800 && code < 0xdc00 && position + 1 < end && layout->text[position + 1] >= 0xdc00 && layout->text[position + 1] < 0xe000) {
			code = 0x10000 + ((code - 0xd800) << 10) + (layout->text[position + 1] - 0xdc00);
			units = 2;
		}
		/* A tab or a line break takes no glyph of its own: it is a space as wide as the text around it. */
		if (code == '\t' || code == '\n' || code == '\r')
			code = ' ';
		silent[count] = format_control(code) != 0;
		codepoints[count] = silent[count] ? ' ' : code;
		run->cluster_map[position - start] = (UINT16)count;
		if (units == 2)
			run->cluster_map[position - start + 1] = (UINT16)count;
		position += units;
		++count;
	}
	run->glyph_count = count;
	IDWriteFontFace_GetGlyphIndices(run->face, codepoints, count, run->glyphs);
	/* A font without the non-breaking hyphen shows the plain one, which looks the same. */
	{
		UINT32 glyph;
		const UINT32 hyphen = '-';
		for (glyph = 0; glyph < count; ++glyph)
			if (codepoints[glyph] == 0x2011 && !run->glyphs[glyph])
				IDWriteFontFace_GetGlyphIndices(run->face, &hyphen, 1, &run->glyphs[glyph]);
	}
	IDWriteFontFace_GetMetrics(run->face, &metrics);
	{
		UINT32 glyph;
		float scale = run->size / (float)metrics.designUnitsPerEm;
		for (glyph = 0; glyph < count; ++glyph) {
			DWRITE_GLYPH_METRICS design;
			float advance;
			if (silent[glyph]) {
				run->advances[glyph] = 0;
				continue;
			}
			if (SUCCEEDED(IDWriteFontFace_GetDesignGlyphMetrics(run->face, &run->glyphs[glyph], 1, &design, FALSE)))
				advance = (float)design.advanceWidth * scale;
			else
				advance = run->size * 0.5f;
			/* Layouts made for GDI use whole-pixel advances, as GDI does. */
			if (layout->gdi_compatible)
				advance = round_float(advance * layout->ppd) / layout->ppd;
			advance += layout->leading_spacing + layout->trailing_spacing;
			if (advance < layout->minimum_advance)
				advance = layout->minimum_advance;
			run->advances[glyph] = advance;
			run->width += advance;
		}
		run->ascent = (float)metrics.ascent * scale;
		run->descent = (float)metrics.descent * scale;
		run->gap = (float)metrics.lineGap * scale;
		run->underline = -(float)metrics.underlinePosition * scale;
		run->underline_thickness = (float)metrics.underlineThickness * scale;
		run->strike = -(float)metrics.strikethroughPosition * scale;
		run->strike_thickness = (float)metrics.strikethroughThickness * scale;
		if (layout->gdi_compatible) {
			run->ascent = round_float(run->ascent * layout->ppd) / layout->ppd;
			run->descent = round_float(run->descent * layout->ppd) / layout->ppd;
			run->gap = round_float(run->gap * layout->ppd) / layout->ppd;
		}
	}
	FREE(codepoints);
	FREE(silent);
	return TRUE;
}

/* The end of the characters from `start` that one run can hold, whose clusters count in 16 bits. */
static UINT32 run_end_from(const TextLayout *layout, UINT32 start, UINT32 limit)
{
	UINT32 end = start + 1;
	while (end < limit && end - start < 0x8000 && same_settings(layout, start, end))
		++end;
	if (end < limit && end - start > 1 && layout->text[end] >= 0xdc00 && layout->text[end] < 0xe000)
		--end;
	return end;
}

/* Whether a line may end after a character of the layout: an object on either side has a say, and is never divided. */
static BOOL line_may_end(const TextLayout *layout, UINT32 position)
{
	const InlineSpan *left = span_at(layout, position), *right;
	DWRITE_BREAK_CONDITION before, after, asked;
	if (position + 1 >= layout->length)
		return TRUE;
	right = span_at(layout, position + 1);
	if (left && left == right)
		return FALSE;
	if (layout->wrapping == DWRITE_WORD_WRAPPING_CHARACTER)
		return layout->text[position + 1] < 0xdc00 || layout->text[position + 1] >= 0xe000;
	asked = break_between(left ? 0xfffc : layout->text[position], right ? 0xfffc : layout->text[position + 1]);
	if (left && SUCCEEDED(IDWriteInlineObject_GetBreakConditions(left->object, &before, &after)) && after != DWRITE_BREAK_CONDITION_NEUTRAL)
		asked = after;
	if (right && asked != DWRITE_BREAK_CONDITION_MAY_NOT_BREAK && SUCCEEDED(IDWriteInlineObject_GetBreakConditions(right->object, &before, &after)) &&
		before != DWRITE_BREAK_CONDITION_NEUTRAL)
		asked = before;
	return asked != DWRITE_BREAK_CONDITION_MAY_NOT_BREAK;
}

/* The text of a layout, as a font fallback asks for it. */
typedef struct {
	const IDWriteTextAnalysisSourceVtbl *vtbl;
	const TextLayout *layout;
} LayoutSource;
#define LAYOUT_SOURCE(self) (((const LayoutSource *)(self))->layout)

static HRESULT STDMETHODCALLTYPE ls_query(IDWriteTextAnalysisSource *self, REFIID iid, void **out)
{
	*out = same_guid(iid, &IID_IUnknown) || same_guid(iid, &IID_IDWriteTextAnalysisSource) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE ls_keep(IDWriteTextAnalysisSource *self) { return 1; }
static HRESULT STDMETHODCALLTYPE ls_text(IDWriteTextAnalysisSource *self, UINT32 position, const WCHAR **text, UINT32 *length)
{
	const TextLayout *layout = LAYOUT_SOURCE(self);
	*text = position < layout->length ? layout->text + position : NULL;
	*length = position < layout->length ? layout->length - position : 0;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE ls_before(IDWriteTextAnalysisSource *self, UINT32 position, const WCHAR **text, UINT32 *length)
{
	*length = min(position, LAYOUT_SOURCE(self)->length);
	*text = *length ? LAYOUT_SOURCE(self)->text : NULL;
	return S_OK;
}
static DWRITE_READING_DIRECTION STDMETHODCALLTYPE ls_reading(IDWriteTextAnalysisSource *self) { return LAYOUT_SOURCE(self)->reading; }
static HRESULT STDMETHODCALLTYPE ls_locale(IDWriteTextAnalysisSource *self, UINT32 position, UINT32 *length, const WCHAR **name)
{
	*length = LAYOUT_SOURCE(self)->length - min(position, LAYOUT_SOURCE(self)->length);
	*name = LAYOUT_SOURCE(self)->locale;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE ls_numbers(IDWriteTextAnalysisSource *self, UINT32 position, UINT32 *length, IDWriteNumberSubstitution **numbers)
{
	*length = LAYOUT_SOURCE(self)->length - min(position, LAYOUT_SOURCE(self)->length);
	*numbers = NULL;
	return S_OK;
}
static const IDWriteTextAnalysisSourceVtbl layout_source_vtbl = {ls_query, ls_keep, ls_keep, ls_text, ls_before, ls_reading, ls_locale, ls_numbers};

/* Whether a character is shown by the font around it: white space, controls, and the joiners and selectors that only change their neighbours. */
static BOOL needs_no_glyph(UINT32 code)
{
	return code < 0x20 || (code < 0x10000 && (is_space((WCHAR)code) || is_newline((WCHAR)code))) || code == 0x2011 || format_control(code) || (code >= 0xfe00 && code <= 0xfe0f);
}

/* Finds the fonts of the characters their own font has no glyph for. A fallback the program gave is asked about every character. */
static void find_stand_ins(TextLayout *layout)
{
	const LayoutSource source = {&layout_source_vtbl, layout};
	IDWriteFontFallback *fallback = layout->fallback ? layout->fallback : get_fallback();
	UINT32 at = 0, end = 0, units, index;
	IDWriteFontFace *own = NULL;
	drop_stand_ins(layout);
	for (at = 0; at < layout->length; at += units) {
		const DWRITE_FONT_WEIGHT weight = (DWRITE_FONT_WEIGHT)layout->weights[at];
		const DWRITE_FONT_STYLE style = (DWRITE_FONT_STYLE)layout->styles[at];
		UINT32 code, mapped = 0;
		IDWriteFont *font = NULL;
		IDWriteFontFace *face = NULL;
		UINT16 glyph = 0;
		float scale = 1;
		if (at >= end) {
			end = run_end_from(layout, at, layout->length);
			if (own)
				IDWriteFontFace_Release(own);
			own = face_for(family_at(layout, at), weight, layout->stretch, style);
		}
		code = next_codepoint(layout->text + at, end - at, &units);
		if (span_at(layout, at) || needs_no_glyph(code) ||
			(!layout->fallback && own && SUCCEEDED(IDWriteFontFace_GetGlyphIndices(own, &code, 1, &glyph)) && glyph))
			continue;
		if (FAILED(IDWriteFontFallback_MapCharacters(fallback, (IDWriteTextAnalysisSource *)&source, at, end - at, NULL, family_at(layout, at), weight,
			style, layout->stretch, &mapped, &font, &scale)) || !font)
			continue;
		if (SUCCEEDED(IDWriteFont_CreateFontFace(font, &face))) {
			units = max(units, min(mapped, end - at));
			for (index = at; index < at + units; ++index) {
				layout->stand_ins[index] = face;
				IDWriteFontFace_AddRef(face);
				layout->stand_in_scales[index] = scale;
			}
			IDWriteFontFace_Release(face);
		}
		IDWriteFont_Release(font);
	}
	if (own)
		IDWriteFontFace_Release(own);
}

/* The advance of every character of the text; the second half of a surrogate pair and what follows the first character of an object have none. */
static float *measure_text(TextLayout *layout)
{
	float *advances = ALLOC((layout->length + 1) * sizeof(float));
	UINT32 start, end, unit;
	for (start = 0; advances && start < layout->length; start = end) {
		TextRun run;
		end = run_end_from(layout, start, layout->length);
		if (build_run(layout, start, end, &run))
			for (unit = 0; unit < end - start; ++unit)
				if (!unit || run.cluster_map[unit] != run.cluster_map[unit - 1])
					advances[start + unit] = run.advances[run.cluster_map[unit]];
		free_run(&run);
	}
	return advances;
}

/* A tab reaches the next multiple of the tab stop. */
static float tab_advance(const TextLayout *layout, float pen, float plain)
{
	return layout->tab > 0 ? layout->tab - (pen - (float)(int)(pen / layout->tab) * layout->tab) : plain;
}

/* Gives the tabs of a line their width and adds up its advances. The width without the white space at its end is the sum up to there, not
 * a difference: a program lays a text out in exactly the width it was told, and it has to fit. */
static void measure_line(const TextLayout *layout, TextLine *line, UINT32 content_end, float *with_space)
{
	UINT32 index, unit;
	float pen = 0;
	for (index = 0; index < line->run_count; ++index) {
		TextRun *run = &line->runs[index];
		run->width = 0;
		for (unit = 0; unit < run->length; ++unit) {
			float *advance = &run->advances[run->cluster_map[unit]];
			if (unit && run->cluster_map[unit] == run->cluster_map[unit - 1])
				continue;
			if (layout->text[run->start + unit] == '\t')
				*advance = tab_advance(layout, pen, *advance);
			pen += *advance;
			run->width += *advance;
			if (run->start + unit < content_end)
				line->width = pen;
		}
	}
	*with_space = pen;
}

/* The advance a character of a line adds, which is that of its cluster for the first one alone. */
static float unit_advance(const TextRun *run, UINT32 unit)
{
	return unit && run->cluster_map[unit] == run->cluster_map[unit - 1] ? 0 : run->advances[run->cluster_map[unit]];
}

static float width_between(const TextLine *line, UINT32 from, UINT32 to)
{
	float width = 0;
	UINT32 index, unit;
	for (index = 0; index < line->run_count; ++index)
		for (unit = 0; unit < line->runs[index].length; ++unit)
			if (line->runs[index].start + unit >= from && line->runs[index].start + unit < to)
				width += unit_advance(&line->runs[index], unit);
	return width;
}

/* Shortens a line that is too wide so that it fits with the trimming sign. With a delimiter the text from the last ones on stays, as the
 * name at the end of a path. */
static void trim_line(const TextLayout *layout, TextLine *line, UINT32 content_end)
{
	DWRITE_INLINE_OBJECT_METRICS sign = {0};
	UINT32 index, unit, left = layout->trimming.delimiterCount;
	float room, pen = 0;
	if (layout->sign && FAILED(IDWriteInlineObject_GetMetrics(layout->sign, &sign)))
		sign.width = 0;
	line->trimmed = TRUE;
	line->cut = line->start;
	line->resumed = content_end;
	while (layout->trimming.delimiter && left && line->resumed > line->start)
		if (layout->text[--line->resumed] == layout->trimming.delimiter)
			--left;
	room = layout->max_width - sign.width - width_between(line, line->resumed, content_end);
	if (left || room < 0) {
		line->resumed = content_end;
		room = layout->max_width - sign.width;
	}
	for (index = 0; index < line->run_count; ++index) {
		const TextRun *run = &line->runs[index];
		for (unit = 0; unit < run->length && run->start + unit < line->resumed; ++unit) {
			if ((pen += unit_advance(run, unit)) > room)
				break;
			if (layout->trimming.granularity == DWRITE_TRIMMING_GRANULARITY_CHARACTER || line_may_end(layout, run->start + unit))
				line->cut = run->start + unit + 1;
		}
		if (pen > room)
			break;
	}
	if (line->cut < line->resumed && layout->text[line->cut] >= 0xdc00 && layout->text[line->cut] < 0xe000 && line->cut > line->start)
		--line->cut;
	line->width = width_between(line, line->start, line->cut) + sign.width + width_between(line, line->resumed, content_end);
}

/* Asks the objects for their size again: a program lays the same text out again after what an object stands for has grown. */
static BOOL objects_changed(TextLayout *layout)
{
	BOOL changed = FALSE;
	UINT32 index;
	for (index = 0; index < layout->span_count; ++index) {
		InlineSpan *span = &layout->spans[index];
		DWRITE_INLINE_OBJECT_METRICS size = {0};
		if (FAILED(IDWriteInlineObject_GetMetrics(span->object, &size)))
			memset(&size, 0, sizeof(size));
		if (size.width != span->size.width || size.height != span->size.height || size.baseline != span->size.baseline) {
			span->size = size;
			changed = TRUE;
		}
	}
	return changed;
}

static void relayout(TextLayout *layout)
{
	UINT32 position = 0, capacity = 0;
	float *advances;
	float limit = layout->wrapping == DWRITE_WORD_WRAPPING_NO_WRAP ? 3.4e38f : layout->max_width;
	if (!objects_changed(layout) && !layout->dirty)
		return;
	free_lines(layout);
	find_stand_ins(layout);
	if (!(advances = measure_text(layout)))
		return;
	layout->dirty = FALSE;
	layout->total_height = layout->widest = layout->widest_with_space = 0;
	/* A text that ends in a line break has an empty line after it. */
	while (position < layout->length || !layout->line_count || layout->lines[layout->line_count - 1].newline) {
		UINT32 start = position, end = position, brk = 0, content_end, newline = 0, run_start, trailing = 0;
		float width = 0;
		TextLine *line;
		BOOL hard = FALSE;
		/* Find where the line ends: at a line break, or at the last break opportunity before the text overflows. */
		while (end < layout->length) {
			WCHAR c = layout->text[end];
			float advance = advances[end];
			if (is_newline(c)) {
				hard = TRUE;
				break;
			}
			if (c == '\t')
				advance = tab_advance(layout, width, advance);
			if (width + advance > limit && end > start && advance > 0 && !is_space(c)) {
				if (brk > start) {
					end = brk;
					break;
				}
				if (layout->wrapping != DWRITE_WORD_WRAPPING_WHOLE_WORD)
					break;
			}
			width += advance;
			++end;
			if (line_may_end(layout, end - 1))
				brk = end;
		}
		content_end = end;
		if (hard) {
			newline = (layout->text[end] == '\r' && end + 1 < layout->length && layout->text[end + 1] == '\n') ? 2 : 1;
		}
		while (content_end > start && is_space(layout->text[content_end - 1])) {
			--content_end;
			++trailing;
		}
		if (layout->line_count == capacity) {
			TextLine *grown;
			capacity = capacity ? capacity * 2 : 8;
			grown = ALLOC(capacity * sizeof(TextLine));
			if (!grown) {
				FREE(advances);
				return;
			}
			if (layout->lines) {
				memcpy(grown, layout->lines, layout->line_count * sizeof(TextLine));
				FREE(layout->lines);
			}
			layout->lines = grown;
		}
		line = &layout->lines[layout->line_count++];
		memset(line, 0, sizeof(*line));
		line->start = start;
		line->length = end - start;
		line->newline = newline;
		line->trailing = trailing;
		/* The runs of the line: stretches of characters with the same font settings. */
		run_start = start;
		{
			UINT32 runs = 0, limit_runs = 4;
			line->runs = ALLOC(limit_runs * sizeof(TextRun));
			while (run_start < end) {
				const UINT32 run_end = run_end_from(layout, run_start, end);
				TextRun *run;
				if (runs == limit_runs) {
					TextRun *grown = ALLOC(limit_runs * 2 * sizeof(TextRun));
					memcpy(grown, line->runs, runs * sizeof(TextRun));
					FREE(line->runs);
					line->runs = grown;
					limit_runs *= 2;
				}
				run = &line->runs[runs];
				if (build_run(layout, run_start, run_end, run)) {
					float ascent = run->ascent, height = run->ascent + run->descent + run->gap;
					if (ascent > line->baseline)
						line->baseline = ascent;
					if (height > line->height)
						line->height = height;
					++runs;
				}
				run_start = run_end;
			}
			line->run_count = runs;
		}
		if (!line->height && layout->line_count) {
			/* An empty line is as tall as the text's font. */
			TextRun probe;
			if (layout->length && build_run(layout, layout->length - 1, layout->length, &probe)) {
				line->baseline = probe.ascent;
				line->height = probe.ascent + probe.descent + probe.gap;
				IDWriteFontFace_Release(probe.face);
				FREE(probe.glyphs);
				FREE(probe.cluster_map);
				FREE(probe.advances);
			} else if (!layout->length) {
				/* No text has no run to ask, so the font of the format answers. */
				IDWriteFontFace *face = face_for(family_at(layout, 0), (DWRITE_FONT_WEIGHT)layout->weights[0], layout->stretch, (DWRITE_FONT_STYLE)layout->styles[0]);
				if (face) {
					DWRITE_FONT_METRICS font;
					float scale;
					IDWriteFontFace_GetMetrics(face, &font);
					scale = layout->sizes[0] / font.designUnitsPerEm;
					line->baseline = font.ascent * scale;
					line->height = (font.ascent + font.descent + font.lineGap) * scale;
					IDWriteFontFace_Release(face);
				}
			}
		}
		{
			float with_space;
			measure_line(layout, line, content_end, &with_space);
			if (layout->trimming.granularity != DWRITE_TRIMMING_GRANULARITY_NONE && line->width > layout->max_width) {
				trim_line(layout, line, content_end);
				with_space = line->width;
			}
			if (with_space > layout->widest_with_space)
				layout->widest_with_space = with_space;
		}
		if (layout->spacing_method == DWRITE_LINE_SPACING_METHOD_UNIFORM && layout->line_spacing > 0) {
			line->height = layout->line_spacing;
			line->baseline = layout->line_baseline;
		}
		if (line->width > layout->widest)
			layout->widest = line->width;
		layout->total_height += line->height;
		position = end + newline;
	}
	FREE(advances);
}

static HRESULT STDMETHODCALLTYPE tl_line_metrics(IDWriteTextLayout *self, DWRITE_LINE_METRICS *metrics, UINT32 max, UINT32 *count)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 index;
	relayout(layout);
	*count = layout->line_count;
	if (!metrics || max < layout->line_count)
		return max < layout->line_count && metrics ? E_NOT_SUFFICIENT_BUFFER : S_OK;
	for (index = 0; index < layout->line_count; ++index) {
		const TextLine *line = &layout->lines[index];
		metrics[index].length = line->length + line->newline;
		metrics[index].trailingWhitespaceLength = line->trailing + line->newline;
		metrics[index].newlineLength = line->newline;
		metrics[index].height = line->height;
		metrics[index].baseline = line->baseline;
		metrics[index].isTrimmed = line->trimmed;
	}
	return S_OK;
}

static float alignment_offset(const TextLayout *layout, float width)
{
	float room = layout->max_width - width;
	if (layout->max_width > 1e9f)
		return 0;
	if (layout->alignment == DWRITE_TEXT_ALIGNMENT_TRAILING)
		return room;
	if (layout->alignment == DWRITE_TEXT_ALIGNMENT_CENTER)
		return room / 2;
	return 0;
}

static float paragraph_offset(const TextLayout *layout)
{
	float room = layout->max_height - layout->total_height;
	if (layout->max_height > 1e9f)
		return 0;
	if (layout->paragraph == DWRITE_PARAGRAPH_ALIGNMENT_FAR)
		return room;
	if (layout->paragraph == DWRITE_PARAGRAPH_ALIGNMENT_CENTER)
		return room / 2;
	return 0;
}

static HRESULT STDMETHODCALLTYPE tl_metrics(IDWriteTextLayout *self, DWRITE_TEXT_METRICS *metrics)
{
	TextLayout *layout = LAYOUT_OF(self);
	relayout(layout);
	memset(metrics, 0, sizeof(*metrics));
	metrics->left = alignment_offset(layout, layout->widest);
	metrics->top = paragraph_offset(layout);
	metrics->width = layout->widest;
	metrics->widthIncludingTrailingWhitespace = layout->widest_with_space;
	metrics->height = layout->total_height;
	metrics->layoutWidth = layout->max_width;
	metrics->layoutHeight = layout->max_height;
	metrics->maxBidiReorderingDepth = 1;
	metrics->lineCount = layout->line_count;
	return S_OK;
}
static float line_top(const TextLayout *layout, UINT32 index);
/* How far the ink of the text reaches past each side of the layout's box, negative where it stays inside. */
static HRESULT STDMETHODCALLTYPE tl_overhang(IDWriteTextLayout *self, DWRITE_OVERHANG_METRICS *metrics)
{
	TextLayout *layout = LAYOUT_OF(self);
	float left = 0, top = 0, right = 0, bottom = 0;
	UINT32 line_index, run_index, glyph;
	BOOL inked = FALSE;
	relayout(layout);
	for (line_index = 0; line_index < layout->line_count; ++line_index) {
		const TextLine *line = &layout->lines[line_index];
		const float baseline = line_top(layout, line_index) + line->baseline;
		float pen = alignment_offset(layout, line->width);
		for (run_index = 0; run_index < line->run_count; ++run_index) {
			const TextRun *run = &line->runs[run_index];
			DWRITE_FONT_METRICS font;
			if (run->inline_object || !run->face) {
				pen += run->width;
				continue;
			}
			IDWriteFontFace_GetMetrics(run->face, &font);
			for (glyph = 0; glyph < run->glyph_count; pen += run->advances[glyph++]) {
				const float scale = run->size / (float)font.designUnitsPerEm;
				DWRITE_GLYPH_METRICS design;
				float ink[4];
				if (FAILED(IDWriteFontFace_GetDesignGlyphMetrics(run->face, &run->glyphs[glyph], 1, &design, FALSE)))
					continue;
				ink[0] = pen + (float)design.leftSideBearing * scale;
				ink[1] = baseline - (float)(design.verticalOriginY - design.topSideBearing) * scale;
				ink[2] = pen + (float)((INT32)design.advanceWidth - design.rightSideBearing) * scale;
				ink[3] = baseline - (float)(design.verticalOriginY - (INT32)design.advanceHeight + design.bottomSideBearing) * scale;
				if (ink[0] >= ink[2] || ink[1] >= ink[3])
					continue;
				left = inked ? min(left, ink[0]) : ink[0];
				top = inked ? min(top, ink[1]) : ink[1];
				right = inked ? max(right, ink[2]) : ink[2];
				bottom = inked ? max(bottom, ink[3]) : ink[3];
				inked = TRUE;
			}
		}
	}
	metrics->left = -left;
	metrics->top = -top;
	metrics->right = right - layout->max_width;
	metrics->bottom = bottom - layout->max_height;
	return S_OK;
}

/* Where the characters of a run that share the glyph of the one at `unit` end. */
static UINT32 cluster_end(const TextRun *run, UINT32 unit)
{
	const UINT16 glyph = run->cluster_map[unit];
	while (++unit < run->length && run->cluster_map[unit] == glyph) {}
	return unit;
}

/* One cluster per character, with the width of its glyph. */
static HRESULT STDMETHODCALLTYPE tl_clusters(IDWriteTextLayout *self, DWRITE_CLUSTER_METRICS *metrics, UINT32 max, UINT32 *count)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 line_index, run_index, total = 0;
	relayout(layout);
	for (line_index = 0; line_index < layout->line_count; ++line_index) {
		const TextLine *line = &layout->lines[line_index];
		for (run_index = 0; run_index < line->run_count; ++run_index) {
			const TextRun *run = &line->runs[run_index];
			UINT32 unit, next;
			for (unit = 0; unit < run->length; unit = next, ++total) {
				next = cluster_end(run, unit);
				if (metrics && total < max) {
					DWRITE_CLUSTER_METRICS *item = &metrics[total];
					memset(item, 0, sizeof(*item));
					item->width = run->advances[run->cluster_map[unit]];
					item->length = (UINT16)(next - unit);
					item->isWhitespace = !run->inline_object && is_space(layout->text[run->start + unit]);
					item->isSoftHyphen = layout->text[run->start + unit] == 0xad;
					item->canWrapLineAfter = line_may_end(layout, run->start + next - 1);
				}
			}
		}
		/* A line break is a cluster of its own, without a width. */
		if (line->newline) {
			if (metrics && total < max) {
				DWRITE_CLUSTER_METRICS *item = &metrics[total];
				memset(item, 0, sizeof(*item));
				item->length = (UINT16)line->newline;
				item->isNewline = item->isWhitespace = item->canWrapLineAfter = TRUE;
			}
			++total;
		}
	}
	*count = total;
	return metrics && max < total ? E_NOT_SUFFICIENT_BUFFER : S_OK;
}

static HRESULT STDMETHODCALLTYPE tl_min_width(IDWriteTextLayout *self, FLOAT *width)
{
	TextLayout *layout = LAYOUT_OF(self);
	float best = 0, current = 0, *advances;
	UINT32 position;
	if (!width)
		return E_INVALIDARG;
	relayout(layout);
	if (!(advances = measure_text(layout)))
		return E_OUTOFMEMORY;
	/* The widest part between two places where a line may end, without the white space after it. */
	for (position = 0; position < layout->length; ++position) {
		const WCHAR c = layout->text[position];
		if (is_newline(c)) {
			current = 0;
			continue;
		}
		current += advances[position];
		if (!is_space(c) && current > best)
			best = current;
		if (line_may_end(layout, position))
			current = 0;
	}
	FREE(advances);
	*width = best;
	return S_OK;
}

/* The x of a text position on its line, from the advances of the characters before it. */
static BOOL locate_position(TextLayout *layout, UINT32 position, UINT32 *line_index, float *x, float *width)
{
	UINT32 index;
	relayout(layout);
	for (index = 0; index < layout->line_count; ++index) {
		const TextLine *line = &layout->lines[index];
		if (position < line->start + line->length + line->newline || index + 1 == layout->line_count) {
			float pen = alignment_offset(layout, line->width);
			UINT32 run_index;
			*width = 0;
			for (run_index = 0; run_index < line->run_count; ++run_index) {
				const TextRun *run = &line->runs[run_index];
				UINT32 unit;
				for (unit = 0; unit < run->length; ++unit) {
					/* A place inside a cluster is that of the cluster. */
					if (run->start + cluster_end(run, unit) > position) {
						*line_index = index;
						*x = pen;
						*width = unit_advance(run, unit);
						return TRUE;
					}
					pen += unit_advance(run, unit);
				}
			}
			*line_index = index;
			*x = pen;
			return TRUE;
		}
	}
	return FALSE;
}

static float line_top(const TextLayout *layout, UINT32 index)
{
	float top = paragraph_offset(layout);
	UINT32 before;
	for (before = 0; before < index; ++before)
		top += layout->lines[before].height;
	return top;
}

static HRESULT STDMETHODCALLTYPE tl_hit_point(IDWriteTextLayout *self, FLOAT x, FLOAT y, WINBOOL *trailing, WINBOOL *inside, DWRITE_HIT_TEST_METRICS *metrics)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 index, found = 0;
	float top;
	relayout(layout);
	memset(metrics, 0, sizeof(*metrics));
	*trailing = FALSE;
	*inside = FALSE;
	if (!layout->line_count)
		return S_OK;
	for (index = 0; index < layout->line_count; ++index) {
		found = index;
		top = line_top(layout, index);
		if (y < top + layout->lines[index].height)
			break;
	}
	{
		const TextLine *line = &layout->lines[found];
		float pen = alignment_offset(layout, line->width);
		UINT32 run_index;
		top = line_top(layout, found);
		for (run_index = 0; run_index < line->run_count; ++run_index) {
			const TextRun *run = &line->runs[run_index];
			UINT32 unit;
			for (unit = 0; unit < run->length; unit = cluster_end(run, unit)) {
				const float advance = unit_advance(run, unit);
				if (x < pen + advance) {
					metrics->textPosition = run->start + unit;
					metrics->length = cluster_end(run, unit) - unit;
					metrics->left = pen;
					metrics->top = top;
					metrics->width = advance;
					metrics->height = line->height;
					metrics->isText = !run->inline_object;
					metrics->isTrimmed = line->trimmed && metrics->textPosition >= line->cut && metrics->textPosition < line->resumed;
					*trailing = x >= pen + advance / 2;
					*inside = x >= pen && y >= top && y < top + line->height;
					return S_OK;
				}
				pen += advance;
			}
		}
		metrics->textPosition = line->start + line->length;
		metrics->left = pen;
		metrics->top = top;
		metrics->height = line->height;
		*trailing = TRUE;
	}
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_hit_position(IDWriteTextLayout *self, UINT32 position, WINBOOL trailing, FLOAT *x, FLOAT *y, DWRITE_HIT_TEST_METRICS *metrics)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 line_index = 0;
	float left = 0, width = 0;
	if (!locate_position(layout, position, &line_index, &left, &width))
		return E_FAIL;
	*x = left + (trailing ? width : 0);
	*y = line_top(layout, line_index);
	if (metrics) {
		memset(metrics, 0, sizeof(*metrics));
		metrics->textPosition = position;
		metrics->length = 1;
		metrics->left = left;
		metrics->top = *y;
		metrics->width = width;
		metrics->height = layout->lines[line_index].height;
		metrics->isText = TRUE;
	}
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_hit_range(IDWriteTextLayout *self, UINT32 position, UINT32 length, FLOAT x, FLOAT y, DWRITE_HIT_TEST_METRICS *metrics, UINT32 max, UINT32 *count)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 index, end;
	if (!count)
		return E_INVALIDARG;
	relayout(layout);
	position = min(position, layout->length);
	end = position + min(length, layout->length - position);
	*count = 0;
	/* A box for every line the range is on. An empty range is a caret on the line it is in. */
	for (index = 0; index < layout->line_count; ++index) {
		const TextLine *line = &layout->lines[index];
		const UINT32 past = line->start + line->length + line->newline;
		const UINT32 from = max(position, line->start), to = min(end, past);
		if (from < to || (position == end && from == position && (position < past || index + 1 == layout->line_count))) {
			if (metrics && *count < max) {
				DWRITE_HIT_TEST_METRICS *box = &metrics[*count];
				memset(box, 0, sizeof(*box));
				box->textPosition = from;
				box->length = to - from;
				box->left = x + alignment_offset(layout, line->width) + width_between(line, line->start, from);
				box->top = y + line_top(layout, index);
				box->width = width_between(line, from, to);
				box->height = line->height;
				box->isText = TRUE;
			}
			++*count;
		}
	}
	return *count > max ? E_NOT_SUFFICIENT_BUFFER : S_OK;
}

/* Draws the characters [from, to) of a run through the program's renderer, with the lines under and across them, and moves the pen past them. */
static HRESULT draw_run(const TextLayout *layout, const TextLine *line, const TextRun *run, UINT32 from, UINT32 to, void *context,
	IDWriteTextRenderer *renderer, float *pen, float baseline)
{
	const DWRITE_MEASURING_MODE mode = !layout->gdi_compatible ? DWRITE_MEASURING_MODE_NATURAL : layout->natural ? DWRITE_MEASURING_MODE_GDI_NATURAL :
		DWRITE_MEASURING_MODE_GDI_CLASSIC;
	const UINT32 first = run->cluster_map[from], last = to < run->length ? run->cluster_map[to] : run->glyph_count;
	const BYTE decorations = layout->decorations[run->start];
	IUnknown *effect = layout->effects[run->start];
	DWRITE_GLYPH_RUN glyphs = {run->face, run->size, last - first, run->glyphs + first, run->advances + first, NULL, FALSE, 0};
	DWRITE_GLYPH_RUN_DESCRIPTION description = {layout->locale, layout->text + run->start + from, to - from, run->cluster_map + from, run->start + from};
	const float x = *pen;
	UINT16 *clusters = NULL;
	HRESULT result = S_OK;
	UINT32 index;
	if (run->inline_object) {
		if (!from && run->width > 0)
			result = renderer->lpVtbl->DrawInlineObject(renderer, context, x, baseline - run->ascent, run->inline_object, FALSE, FALSE, effect);
		*pen += from ? 0 : run->width;
		return result;
	}
	for (index = first; index < last; ++index)
		*pen += run->advances[index];
	/* The clusters of a part count from its own first glyph. */
	if (first) {
		if (!(clusters = ALLOC((to - from) * sizeof(UINT16))))
			return E_OUTOFMEMORY;
		for (index = from; index < to; ++index)
			clusters[index - from] = (UINT16)(run->cluster_map[index] - first);
		description.clusterMap = clusters;
	}
	result = renderer->lpVtbl->DrawGlyphRun(renderer, context, x, baseline, mode, &glyphs, &description, effect);
	FREE(clusters);
	if (SUCCEEDED(result) && decorations & UNDERLINED) {
		const DWRITE_UNDERLINE under = {*pen - x, run->underline_thickness, run->underline, line->height, layout->reading, layout->flow, layout->locale, mode};
		result = renderer->lpVtbl->DrawUnderline(renderer, context, x, baseline, &under, effect);
	}
	if (SUCCEEDED(result) && decorations & STRUCK) {
		const DWRITE_STRIKETHROUGH across = {*pen - x, run->strike_thickness, run->strike, layout->reading, layout->flow, layout->locale, mode};
		result = renderer->lpVtbl->DrawStrikethrough(renderer, context, x, baseline, &across, effect);
	}
	return result;
}

/* Draws each line as a glyph run through the program's renderer. */
static HRESULT STDMETHODCALLTYPE tl_draw(IDWriteTextLayout *self, void *context, IDWriteTextRenderer *renderer, FLOAT origin_x, FLOAT origin_y)
{
	TextLayout *layout = LAYOUT_OF(self);
	DWRITE_INLINE_OBJECT_METRICS sign;
	UINT32 line_index, run_index;
	HRESULT result = S_OK;
	float top;
	relayout(layout);
	top = origin_y + paragraph_offset(layout);
	for (line_index = 0; line_index < layout->line_count; ++line_index) {
		const TextLine *line = &layout->lines[line_index];
		float pen = origin_x + alignment_offset(layout, line->width);
		for (run_index = 0; SUCCEEDED(result) && run_index < line->run_count; ++run_index) {
			const TextRun *run = &line->runs[run_index];
			const UINT32 end = run->start + run->length, cut = line->trimmed ? line->cut : end;
			if (run->start < cut)
				result = draw_run(layout, line, run, 0, min(end, cut) - run->start, context, renderer, &pen, top + line->baseline);
			if (SUCCEEDED(result) && line->trimmed && layout->sign && cut >= run->start && cut < end &&
				SUCCEEDED(result = IDWriteInlineObject_GetMetrics(layout->sign, &sign))) {
				result = renderer->lpVtbl->DrawInlineObject(renderer, context, pen, top + line->baseline - sign.baseline, layout->sign, FALSE, FALSE,
					layout->effects[cut]);
				pen += sign.width;
			}
			if (SUCCEEDED(result) && line->trimmed && end > line->resumed)
				result = draw_run(layout, line, run, max(run->start, line->resumed) - run->start, run->length, context, renderer, &pen, top + line->baseline);
		}
		top += line->height;
	}
	return result;
}

/* IDWriteTextFormat1 and IDWriteTextLayout1 each add their methods past the end of the table they extend. */
static HRESULT STDMETHODCALLTYPE f1_set_vertical(IDWriteTextLayout *self, DWRITE_VERTICAL_GLYPH_ORIENTATION value) { LAYOUT_OF(self)->vertical_orientation = value; return S_OK; }
static DWRITE_VERTICAL_GLYPH_ORIENTATION STDMETHODCALLTYPE f1_get_vertical(IDWriteTextLayout *self) { return LAYOUT_OF(self)->vertical_orientation; }
static HRESULT STDMETHODCALLTYPE f1_set_last_line(IDWriteTextLayout *self, WINBOOL wrapping) { LAYOUT_OF(self)->last_line_unwrapped = !wrapping; return S_OK; }
static WINBOOL STDMETHODCALLTYPE f1_get_last_line(IDWriteTextLayout *self) { return !LAYOUT_OF(self)->last_line_unwrapped; }
static HRESULT STDMETHODCALLTYPE f1_set_optical(IDWriteTextLayout *self, DWRITE_OPTICAL_ALIGNMENT value) { LAYOUT_OF(self)->optical = value; return S_OK; }
static DWRITE_OPTICAL_ALIGNMENT STDMETHODCALLTYPE f1_get_optical(IDWriteTextLayout *self) { return LAYOUT_OF(self)->optical; }
static HRESULT STDMETHODCALLTYPE f1_set_fallback(IDWriteTextLayout *self, IDWriteFontFallback *fallback)
{
	TextLayout *layout = LAYOUT_OF(self);
	if (fallback)
		IDWriteFontFallback_AddRef(fallback);
	if (layout->fallback)
		IDWriteFontFallback_Release(layout->fallback);
	layout->fallback = fallback;
	layout->dirty = TRUE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE f1_get_fallback(IDWriteTextLayout *self, IDWriteFontFallback **fallback)
{
	if (!fallback)
		return E_POINTER;
	*fallback = LAYOUT_OF(self)->fallback;
	if (*fallback)
		IDWriteFontFallback_AddRef(*fallback);
	return S_OK;
}

static void whole_text(TextLayout *layout, DWRITE_TEXT_RANGE *range)
{
	if (range) {
		range->startPosition = 0;
		range->length = layout->length;
	}
}
static HRESULT STDMETHODCALLTYPE l1_set_kerning(IDWriteTextLayout *self, WINBOOL enabled, DWRITE_TEXT_RANGE range) { LAYOUT_OF(self)->pair_kerning = enabled; return S_OK; }
static HRESULT STDMETHODCALLTYPE l1_get_kerning(IDWriteTextLayout *self, UINT32 position, WINBOOL *enabled, DWRITE_TEXT_RANGE *range)
{
	if (!enabled)
		return E_POINTER;
	*enabled = LAYOUT_OF(self)->pair_kerning;
	whole_text(LAYOUT_OF(self), range);
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE l1_set_spacing(IDWriteTextLayout *self, FLOAT leading, FLOAT trailing, FLOAT minimum, DWRITE_TEXT_RANGE range)
{
	TextLayout *layout = LAYOUT_OF(self);
	if (minimum < 0)
		return E_INVALIDARG;
	layout->leading_spacing = leading;
	layout->trailing_spacing = trailing;
	layout->minimum_advance = minimum;
	layout->dirty = TRUE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE l1_get_spacing(IDWriteTextLayout *self, UINT32 position, FLOAT *leading, FLOAT *trailing, FLOAT *minimum, DWRITE_TEXT_RANGE *range)
{
	TextLayout *layout = LAYOUT_OF(self);
	if (!leading || !trailing || !minimum)
		return E_POINTER;
	*leading = layout->leading_spacing;
	*trailing = layout->trailing_spacing;
	*minimum = layout->minimum_advance;
	whole_text(layout, range);
	return S_OK;
}

/* IDWriteTextFormat2 adds the line spacing as one structure, IDWriteTextFormat3 the font axis values, after IDWriteTextFormat1's eight. */
static HRESULT STDMETHODCALLTYPE f2_set_spacing(IDWriteTextLayout *self, const DWRITE_LINE_SPACING *spacing)
{
	if (!spacing)
		return E_INVALIDARG;
	LAYOUT_OF(self)->leading_before = spacing->leadingBefore;
	LAYOUT_OF(self)->gap_usage = spacing->fontLineGapUsage;
	return tl_set_line_spacing(self, spacing->method, spacing->height, spacing->baseline);
}
static HRESULT STDMETHODCALLTYPE f2_get_spacing(IDWriteTextLayout *self, DWRITE_LINE_SPACING *spacing)
{
	if (!spacing)
		return E_INVALIDARG;
	tl_get_line_spacing(self, &spacing->method, &spacing->height, &spacing->baseline);
	spacing->leadingBefore = LAYOUT_OF(self)->leading_before;
	spacing->fontLineGapUsage = LAYOUT_OF(self)->gap_usage;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE f3_set_axes(IDWriteTextLayout *self, const DWRITE_FONT_AXIS_VALUE *values, UINT32 count)
{
	TextLayout *layout = LAYOUT_OF(self);
	DWRITE_FONT_AXIS_VALUE *kept = NULL;
	if (count && !values)
		return E_INVALIDARG;
	if (count && !(kept = ALLOC(count * sizeof(*kept))))
		return E_OUTOFMEMORY;
	if (count)
		memcpy(kept, values, count * sizeof(*kept));
	FREE(layout->axes);
	layout->axes = kept;
	layout->axis_count = count;
	return S_OK;
}
static UINT32 STDMETHODCALLTYPE f3_axis_count(IDWriteTextLayout *self) { return LAYOUT_OF(self)->axis_count; }
static HRESULT STDMETHODCALLTYPE f3_get_axes(IDWriteTextLayout *self, DWRITE_FONT_AXIS_VALUE *values, UINT32 count)
{
	TextLayout *layout = LAYOUT_OF(self);
	if (count < layout->axis_count)
		return E_NOT_SUFFICIENT_BUFFER;
	if (layout->axis_count)
		memcpy(values, layout->axes, layout->axis_count * sizeof(*values));
	return S_OK;
}
static DWRITE_AUTOMATIC_FONT_AXES STDMETHODCALLTYPE f3_get_automatic(IDWriteTextLayout *self) { return LAYOUT_OF(self)->automatic_axes; }
static HRESULT STDMETHODCALLTYPE f3_set_automatic(IDWriteTextLayout *self, DWRITE_AUTOMATIC_FONT_AXES axes)
{
	LAYOUT_OF(self)->automatic_axes = axes;
	return S_OK;
}

/* IDWriteTextLayout2 to 4 add, after IDWriteTextLayout1's four, the metrics with the trailing white space, the settings a format of the
   first newer kind has, the line spacing as one structure and line metrics with leading, then the font axis values; this layout keeps
   those for the whole text, whichever range they are set on, as it does kerning and spacing. */
static HRESULT STDMETHODCALLTYPE l2_metrics(IDWriteTextLayout *self, DWRITE_TEXT_METRICS1 *metrics)
{
	HRESULT result;
	if (!metrics)
		return E_INVALIDARG;
	if (FAILED(result = tl_metrics(self, (DWRITE_TEXT_METRICS *)metrics)))
		return result;
	metrics->heightIncludingTrailingWhitespace = metrics->height;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE l3_invalidate(IDWriteTextLayout *self)
{
	LAYOUT_OF(self)->dirty = TRUE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE l3_line_metrics(IDWriteTextLayout *self, DWRITE_LINE_METRICS1 *metrics, UINT32 max, UINT32 *count)
{
	DWRITE_LINE_METRICS *plain = NULL;
	HRESULT result;
	UINT32 index, filled;
	if (max && !(plain = ALLOC(max * sizeof(*plain))))
		return E_OUTOFMEMORY;
	result = tl_line_metrics(self, plain, max, count);
	filled = SUCCEEDED(result) && count ? (*count < max ? *count : max) : 0;
	for (index = 0; index < filled; ++index) {
		memcpy(&metrics[index], &plain[index], sizeof(*plain));
		metrics[index].leadingBefore = 0.0f;
		metrics[index].leadingAfter = 0.0f;
	}
	FREE(plain);
	return result;
}
static HRESULT STDMETHODCALLTYPE l4_set_axes(IDWriteTextLayout *self, const DWRITE_FONT_AXIS_VALUE *values, UINT32 count, DWRITE_TEXT_RANGE range)
{
	return f3_set_axes(self, values, count);
}
static UINT32 STDMETHODCALLTYPE l4_axis_count(IDWriteTextLayout *self, UINT32 position) { return LAYOUT_OF(self)->axis_count; }
static HRESULT STDMETHODCALLTYPE l4_get_axes(IDWriteTextLayout *self, UINT32 position, DWRITE_FONT_AXIS_VALUE *values, UINT32 count, DWRITE_TEXT_RANGE *range)
{
	if (range) {
		range->startPosition = 0;
		range->length = LAYOUT_OF(self)->length;
	}
	return f3_get_axes(self, values, count);
}

static void *Layout_table_[IDWriteTextLayout_methods + 22];
static void *Format_table_[IDWriteTextFormat_methods + 15];
static BOOL text_tables_ready;

static HRESULT STDMETHODCALLTYPE tl_set_inline(IDWriteTextLayout *self, IDWriteInlineObject *object, DWRITE_TEXT_RANGE range)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 index, kept = 0;
	InlineSpan *grown;
	if (range.startPosition > layout->length || range.length > layout->length - range.startPosition)
		return E_INVALIDARG;
	/* A new range replaces the spans it overlaps. */
	for (index = 0; index < layout->span_count; ++index) {
		const InlineSpan span = layout->spans[index];
		if (span.start < range.startPosition + range.length && range.startPosition < span.start + span.length)
			IDWriteInlineObject_Release(span.object);
		else
			layout->spans[kept++] = span;
	}
	layout->span_count = kept;
	layout->dirty = TRUE;
	if (!object || !range.length)
		return S_OK;
	if (!(grown = ALLOC((kept + 1) * sizeof(InlineSpan))))
		return E_OUTOFMEMORY;
	if (kept)
		memcpy(grown, layout->spans, kept * sizeof(InlineSpan));
	FREE(layout->spans);
	layout->spans = grown;
	IDWriteInlineObject_AddRef(object);
	grown[kept].object = object;
	grown[kept].start = range.startPosition;
	grown[kept].length = range.length;
	layout->span_count = kept + 1;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_get_inline(IDWriteTextLayout *self, UINT32 position, IDWriteInlineObject **object, DWRITE_TEXT_RANGE *range)
{
	const InlineSpan *span = span_at(LAYOUT_OF(self), position);
	if (object) {
		*object = span ? span->object : NULL;
		if (span)
			IDWriteInlineObject_AddRef(span->object);
	}
	if (range && span) {
		range->startPosition = span->start;
		range->length = span->length;
	}
	return S_OK;
}

static void init_text_tables(void)
{
	if (text_tables_ready)
		return;
	memcpy(Layout_table_, IDWriteTextLayout_table, sizeof(IDWriteTextLayout_table));
#define SET(name, function) Layout_table_[IDWriteTextLayout_##name] = (void *)function
	SET(QueryInterface, tl_query); SET(AddRef, tl_add_ref); SET(Release, tl_release);
	SET(SetTextAlignment, tl_set_alignment); SET(SetParagraphAlignment, tl_set_paragraph); SET(SetWordWrapping, tl_set_wrapping);
	SET(SetReadingDirection, tl_set_reading); SET(SetFlowDirection, tl_set_flow); SET(SetIncrementalTabStop, tl_set_tab);
	SET(SetInlineObject, tl_set_inline); SET(GetInlineObject, tl_get_inline);
	SET(SetTrimming, tl_set_trimming); SET(SetLineSpacing, tl_set_line_spacing);
	SET(GetTextAlignment, tl_get_alignment); SET(GetParagraphAlignment, tl_get_paragraph); SET(GetWordWrapping, tl_get_wrapping);
	SET(GetReadingDirection, tl_get_reading); SET(GetFlowDirection, tl_get_flow); SET(GetIncrementalTabStop, tl_get_tab);
	SET(GetTrimming, tl_get_trimming); SET(GetLineSpacing, tl_get_line_spacing);
	SET(GetFontCollection, tl_format_collection); SET(GetFontFamilyNameLength, tl_format_family_length); SET(GetFontFamilyName, tl_format_family);
	SET(GetFontWeight, tl_format_weight); SET(GetFontStyle, tl_format_style); SET(GetFontStretch, tl_format_stretch); SET(GetFontSize, tl_format_size);
	SET(GetLocaleNameLength, tl_format_locale_length); SET(GetLocaleName, tl_format_locale);
	SET(SetMaxWidth, tl_set_max_width); SET(SetMaxHeight, tl_set_max_height); SET(SetFontCollection, tl_set_collection);
	SET(SetFontFamilyName, tl_set_family); SET(SetFontWeight, tl_set_weight); SET(SetFontStyle, tl_set_style); SET(SetFontStretch, tl_set_stretch);
	SET(SetFontSize, tl_set_size); SET(SetUnderline, tl_set_underline); SET(SetStrikethrough, tl_set_strikethrough);
	SET(SetDrawingEffect, tl_set_effect); SET(SetLocaleName, tl_set_locale);
	SET(GetMaxWidth, tl_get_max_width); SET(GetMaxHeight, tl_get_max_height);
	SET(IDWriteTextLayout_GetFontCollection, tl_get_collection_at); SET(IDWriteTextLayout_GetFontFamilyNameLength, tl_get_family_length_at);
	SET(IDWriteTextLayout_GetFontFamilyName, tl_get_family_at); SET(IDWriteTextLayout_GetFontWeight, tl_get_weight_at);
	SET(IDWriteTextLayout_GetFontStyle, tl_get_style_at); SET(IDWriteTextLayout_GetFontStretch, tl_get_stretch_at); SET(IDWriteTextLayout_GetFontSize, tl_get_size_at);
	SET(GetUnderline, tl_get_underline_at); SET(GetStrikethrough, tl_get_strikethrough_at); SET(GetDrawingEffect, tl_get_effect_at);
	SET(IDWriteTextLayout_GetLocaleNameLength, tl_get_locale_length_at); SET(IDWriteTextLayout_GetLocaleName, tl_get_locale_at);
	SET(Draw, tl_draw); SET(GetLineMetrics, tl_line_metrics); SET(GetMetrics, tl_metrics); SET(GetOverhangMetrics, tl_overhang);
	SET(GetClusterMetrics, tl_clusters); SET(DetermineMinWidth, tl_min_width); SET(HitTestPoint, tl_hit_point);
	SET(HitTestTextPosition, tl_hit_position); SET(HitTestTextRange, tl_hit_range);
#undef SET
	/* A text format is the front of the same object: its table is the layout's methods that a format has. */
	memcpy(Format_table_, Layout_table_, IDWriteTextFormat_methods * sizeof(void *));
	{
		void *const layout1[] = {(void *)l1_set_kerning, (void *)l1_get_kerning, (void *)l1_set_spacing, (void *)l1_get_spacing};
		void *const format1[] = {(void *)f1_set_vertical, (void *)f1_get_vertical, (void *)f1_set_last_line, (void *)f1_get_last_line,
			(void *)f1_set_optical, (void *)f1_get_optical, (void *)f1_set_fallback, (void *)f1_get_fallback};
		void *const layout4[] = {(void *)l2_metrics, (void *)f1_set_vertical, (void *)f1_get_vertical, (void *)f1_set_last_line,
			(void *)f1_get_last_line, (void *)f1_set_optical, (void *)f1_get_optical, (void *)f1_set_fallback, (void *)f1_get_fallback,
			(void *)l3_invalidate, (void *)f2_set_spacing, (void *)f2_get_spacing, (void *)l3_line_metrics,
			(void *)l4_set_axes, (void *)l4_axis_count, (void *)l4_get_axes, (void *)f3_get_automatic, (void *)f3_set_automatic};
		memcpy(Layout_table_ + IDWriteTextLayout_methods, layout1, sizeof(layout1));
		memcpy(Layout_table_ + IDWriteTextLayout_methods + 4, layout4, sizeof(layout4));
		void *const format3[] = {(void *)f2_set_spacing, (void *)f2_get_spacing, (void *)f3_set_axes, (void *)f3_axis_count, (void *)f3_get_axes,
			(void *)f3_get_automatic, (void *)f3_set_automatic};
		memcpy(Format_table_ + IDWriteTextFormat_methods, format1, sizeof(format1));
		memcpy(Format_table_ + IDWriteTextFormat_methods + 8, format3, sizeof(format3));
		memcpy(Format_face_table_, Format_table_, sizeof(Format_table_));
	}
	text_tables_ready = TRUE;
}

static TextLayout *make_layout(const WCHAR *text, UINT32 length, const WCHAR *family, DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STYLE style,
	DWRITE_FONT_STRETCH stretch, FLOAT size, const WCHAR *locale, BOOL is_layout)
{
	TextLayout *layout;
	UINT32 index;
	init_text_tables();
	layout = ALLOC(sizeof(TextLayout));
	if (!layout)
		return NULL;
	layout->vtbl = (const IDWriteTextLayoutVtbl *)(is_layout ? Layout_table_ : Format_table_);
	layout->format_face = Format_face_table_;
	layout->refs = 1;
	layout->length = length;
	layout->text = ALLOC((length + 1) * sizeof(WCHAR));
	layout->family = wdup(family);
	layout->locale = wdup(locale ? locale : L"en-us");
	layout->sizes = ALLOC((length + 1) * sizeof(float));
	layout->weights = ALLOC((length + 1) * sizeof(UINT32));
	layout->styles = ALLOC((length + 1) * sizeof(UINT32));
	layout->families = ALLOC((length + 1) * sizeof(WCHAR *));
	layout->decorations = ALLOC(length + 1);
	layout->effects = ALLOC((length + 1) * sizeof(IUnknown *));
	layout->stand_ins = ALLOC((length + 1) * sizeof(IDWriteFontFace *));
	layout->stand_in_scales = ALLOC((length + 1) * sizeof(float));
	if (!layout->text || !layout->family || !layout->locale || !layout->sizes || !layout->weights || !layout->styles || !layout->families || !layout->decorations ||
		!layout->effects || !layout->stand_ins || !layout->stand_in_scales) {
		tl_release((IDWriteTextLayout *)layout);
		return NULL;
	}
	if (text)
		memcpy(layout->text, text, length * sizeof(WCHAR));
	for (index = 0; index <= length; ++index) {
		layout->sizes[index] = size;
		layout->weights[index] = weight;
		layout->styles[index] = style;
	}
	layout->stretch = stretch;
	layout->max_width = layout->max_height = 3.4e38f;
	layout->ppd = 1.0f;
	layout->is_layout = is_layout;
	layout->dirty = TRUE;
	layout->tab = size * 4;
	return layout;
}

static HRESULT STDMETHODCALLTYPE factory_create_format(IDWriteFactory2 *self, const WCHAR *family, IDWriteFontCollection *collection, DWRITE_FONT_WEIGHT weight,
	DWRITE_FONT_STYLE style, DWRITE_FONT_STRETCH stretch, FLOAT size, const WCHAR *locale, IDWriteTextFormat **format)
{
	TextLayout *layout;
	if (!format)
		return E_POINTER;
	*format = NULL;
	if (!family || size <= 0)
		return E_INVALIDARG;
	layout = make_layout(NULL, 0, family, weight, style, stretch, size, locale, FALSE);
	if (!layout)
		return E_OUTOFMEMORY;
	*format = (IDWriteTextFormat *)layout;
	return S_OK;
}

/* The layout copies the format's settings for the whole text. */
static HRESULT layout_from_format(const WCHAR *text, UINT32 length, IDWriteTextFormat *format, float width, float height, float ppd, BOOL gdi, BOOL natural, IDWriteTextLayout **result)
{
	TextLayout *source = LAYOUT_OF(format), *layout;
	if (!result)
		return E_POINTER;
	*result = NULL;
	if (!format || (length && !text))
		return E_INVALIDARG;
	layout = make_layout(text, length, source->family, source->length ? 0 : 0, 0, source->stretch, 0, source->locale, TRUE);
	if (!layout)
		return E_OUTOFMEMORY;
	{
		/* A format carries its settings in the first slot of the arrays kept for it. */
		UINT32 index;
		for (index = 0; index <= length; ++index) {
			layout->sizes[index] = source->sizes[0];
			layout->weights[index] = source->weights[0];
			layout->styles[index] = source->styles[0];
		}
	}
	layout->alignment = source->alignment;
	layout->paragraph = source->paragraph;
	layout->wrapping = source->wrapping;
	layout->reading = source->reading;
	layout->flow = source->flow;
	layout->tab = source->tab;
	layout->trimming = source->trimming;
	if ((layout->sign = source->sign))
		IDWriteInlineObject_AddRef(layout->sign);
	layout->vertical_orientation = source->vertical_orientation;
	layout->optical = source->optical;
	layout->last_line_unwrapped = source->last_line_unwrapped;
	if (source->fallback) {
		layout->fallback = source->fallback;
		IDWriteFontFallback_AddRef(layout->fallback);
	}
	layout->spacing_method = source->spacing_method;
	layout->line_spacing = source->line_spacing;
	layout->line_baseline = source->line_baseline;
	layout->leading_before = source->leading_before;
	layout->gap_usage = source->gap_usage;
	layout->automatic_axes = source->automatic_axes;
	if (source->axis_count && f3_set_axes((IDWriteTextLayout *)layout, source->axes, source->axis_count) != S_OK) {
		tl_release((IDWriteTextLayout *)layout);
		return E_OUTOFMEMORY;
	}
	layout->max_width = width;
	layout->max_height = height;
	layout->ppd = ppd > 0 ? ppd : 1.0f;
	layout->gdi_compatible = gdi;
	layout->natural = natural;
	*result = (IDWriteTextLayout *)layout;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE factory_create_layout(IDWriteFactory2 *self, const WCHAR *text, UINT32 length, IDWriteTextFormat *format, FLOAT width, FLOAT height, IDWriteTextLayout **layout)
{
	return layout_from_format(text, length, format, width, height, 1.0f, FALSE, FALSE, layout);
}
static HRESULT STDMETHODCALLTYPE factory_create_gdi_layout(IDWriteFactory2 *self, const WCHAR *text, UINT32 length, IDWriteTextFormat *format, FLOAT width, FLOAT height,
	FLOAT ppd, const DWRITE_MATRIX *transform, WINBOOL natural, IDWriteTextLayout **layout)
{
	return layout_from_format(text, length, format, width, height, ppd, TRUE, natural, layout);
}

/* ---- the ellipsis trimming sign: an inline object that measures and draws U+2026 in the format it was made for ---- */
typedef struct {
	const IDWriteInlineObjectVtbl *vtbl;
	LONG refs;
	IDWriteTextLayout *layout;
} TrimmingSign;

#define SIGN_OF(self) ((TrimmingSign *)(self))

static HRESULT STDMETHODCALLTYPE sign_query(IDWriteInlineObject *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same_guid(iid, &IID_IUnknown) || same_guid(iid, &IID_IDWriteInlineObject)) {
		InterlockedIncrement(&SIGN_OF(self)->refs);
		*out = self;
		return S_OK;
	}
	*out = NULL;
	return no_interface(iid);
}
static ULONG STDMETHODCALLTYPE sign_add_ref(IDWriteInlineObject *self) { return (ULONG)InterlockedIncrement(&SIGN_OF(self)->refs); }
static ULONG STDMETHODCALLTYPE sign_release(IDWriteInlineObject *self)
{
	const LONG refs = InterlockedDecrement(&SIGN_OF(self)->refs);
	if (!refs) {
		IDWriteTextLayout_Release(SIGN_OF(self)->layout);
		FREE(self);
	}
	return (ULONG)refs;
}
static HRESULT STDMETHODCALLTYPE sign_draw(IDWriteInlineObject *self, void *context, IDWriteTextRenderer *renderer, FLOAT x, FLOAT y, WINBOOL sideways,
	WINBOOL rtl, IUnknown *effect)
{
	const DWRITE_TEXT_RANGE whole = {0, 1};
	/* The sign is drawn as the text it stands for. */
	IDWriteTextLayout_SetDrawingEffect(SIGN_OF(self)->layout, effect, whole);
	return IDWriteTextLayout_Draw(SIGN_OF(self)->layout, context, renderer, x, y);
}
static HRESULT STDMETHODCALLTYPE sign_metrics(IDWriteInlineObject *self, DWRITE_INLINE_OBJECT_METRICS *metrics)
{
	DWRITE_TEXT_METRICS text;
	DWRITE_LINE_METRICS line;
	UINT32 lines = 0;
	HRESULT result = IDWriteTextLayout_GetMetrics(SIGN_OF(self)->layout, &text);
	if (FAILED(result))
		return result;
	metrics->width = text.widthIncludingTrailingWhitespace;
	metrics->height = text.height;
	metrics->baseline = SUCCEEDED(IDWriteTextLayout_GetLineMetrics(SIGN_OF(self)->layout, &line, 1, &lines)) && lines ? line.baseline : text.height;
	metrics->supportsSideways = FALSE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE sign_overhang(IDWriteInlineObject *self, DWRITE_OVERHANG_METRICS *overhangs)
{
	return IDWriteTextLayout_GetOverhangMetrics(SIGN_OF(self)->layout, overhangs);
}
static HRESULT STDMETHODCALLTYPE sign_breaks(IDWriteInlineObject *self, DWRITE_BREAK_CONDITION *before, DWRITE_BREAK_CONDITION *after)
{
	*before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
	return S_OK;
}

static const IDWriteInlineObjectVtbl sign_vtbl = {sign_query, sign_add_ref, sign_release, sign_draw, sign_metrics, sign_overhang, sign_breaks};

static HRESULT STDMETHODCALLTYPE factory_ellipsis_sign(IDWriteFactory2 *self, IDWriteTextFormat *format, IDWriteInlineObject **out)
{
	static const WCHAR ellipsis[] = {0x2026, 0};
	TrimmingSign *sign;
	HRESULT result;
	if (!format || !out)
		return E_INVALIDARG;
	if (!(sign = ALLOC(sizeof(*sign))))
		return E_OUTOFMEMORY;
	if (FAILED(result = layout_from_format(ellipsis, 1, format, 1e6f, 1e6f, 1.0f, FALSE, FALSE, &sign->layout))) {
		FREE(sign);
		return result;
	}
	/* The sign starts where it is drawn, however the text it shortens is aligned. */
	{
		const DWRITE_TRIMMING none = {DWRITE_TRIMMING_GRANULARITY_NONE, 0, 0};
		IDWriteTextLayout_SetTextAlignment(sign->layout, DWRITE_TEXT_ALIGNMENT_LEADING);
		IDWriteTextLayout_SetParagraphAlignment(sign->layout, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
		IDWriteTextLayout_SetTrimming(sign->layout, &none, NULL);
	}
	sign->vtbl = &sign_vtbl;
	sign->refs = 1;
	*out = (IDWriteInlineObject *)sign;
	return S_OK;
}

/* ---- the bitmap render target ---- */
typedef struct {
	const IDWriteBitmapRenderTargetVtbl *vtbl;
	LONG refs;
	HDC dc;
	HBITMAP bitmap, previous;
	UINT32 *bits;
	UINT32 width, height;
	float ppd;
	DWRITE_MATRIX transform;
} Target;

#define TARGET_OF(self) ((Target *)(self))

static HRESULT STDMETHODCALLTYPE target_query(IDWriteBitmapRenderTarget *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same_guid(iid, &IID_IUnknown) || same_guid(iid, &IID_IDWriteBitmapRenderTarget)) {
		InterlockedIncrement(&TARGET_OF(self)->refs);
		*out = self;
		return S_OK;
	}
	*out = NULL;
	return no_interface(iid);
}
static ULONG STDMETHODCALLTYPE target_add_ref(IDWriteBitmapRenderTarget *self) { return (ULONG)InterlockedIncrement(&TARGET_OF(self)->refs); }
static ULONG STDMETHODCALLTYPE target_release(IDWriteBitmapRenderTarget *self)
{
	Target *target = TARGET_OF(self);
	LONG refs = InterlockedDecrement(&target->refs);
	if (!refs) {
		if (target->dc && target->previous)
			SelectObject(target->dc, target->previous);
		if (target->bitmap)
			DeleteObject(target->bitmap);
		if (target->dc)
			DeleteDC(target->dc);
		FREE(target);
	}
	return (ULONG)refs;
}

/* A glyph run is drawn from the alpha texture of its analysis: each pixel moves toward the text color by the coverage of its color channels. */
static HRESULT STDMETHODCALLTYPE target_draw(IDWriteBitmapRenderTarget *self, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN *run,
	IDWriteRenderingParams *params, COLORREF color, RECT *black_box)
{
	Target *target = TARGET_OF(self);
	IDWriteGlyphRunAnalysis *analysis = NULL;
	RECT bounds;
	BYTE *alpha;
	HRESULT result;
	int row, column;
	if (black_box)
		memset(black_box, 0, sizeof(*black_box));
	if (!run || !run->glyphCount)
		return S_OK;
	result = create_analysis(run, &target->transform, mode == DWRITE_MEASURING_MODE_NATURAL ? DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC : DWRITE_RENDERING_MODE_CLEARTYPE_GDI_CLASSIC, x, y, &analysis);
	if (FAILED(result))
		return result;
	result = IDWriteGlyphRunAnalysis_GetAlphaTextureBounds(analysis, DWRITE_TEXTURE_CLEARTYPE_3x1, &bounds);
	if (FAILED(result) || bounds.right <= bounds.left || bounds.bottom <= bounds.top) {
		IDWriteGlyphRunAnalysis_Release(analysis);
		return FAILED(result) ? result : S_OK;
	}
	alpha = ALLOC((size_t)(bounds.right - bounds.left) * (bounds.bottom - bounds.top) * 3);
	if (!alpha) {
		IDWriteGlyphRunAnalysis_Release(analysis);
		return E_OUTOFMEMORY;
	}
	result = IDWriteGlyphRunAnalysis_CreateAlphaTexture(analysis, DWRITE_TEXTURE_CLEARTYPE_3x1, &bounds, alpha, (UINT32)((bounds.right - bounds.left) * (bounds.bottom - bounds.top) * 3));
	if (SUCCEEDED(result)) {
		const BYTE red = GetRValue(color), green = GetGValue(color), blue = GetBValue(color);
		for (row = bounds.top; row < bounds.bottom; ++row) {
			for (column = bounds.left; column < bounds.right; ++column) {
				const BYTE *coverage = alpha + ((size_t)(row - bounds.top) * (bounds.right - bounds.left) + (column - bounds.left)) * 3;
				UINT32 *pixel;
				UINT32 old;
				BYTE out_red, out_green, out_blue;
				if (column < 0 || row < 0 || (UINT32)column >= target->width || (UINT32)row >= target->height || (!coverage[0] && !coverage[1] && !coverage[2]))
					continue;
				pixel = &target->bits[(size_t)row * target->width + column];
				old = *pixel;
				out_red = (BYTE)(((old >> 16) & 255) + ((int)red - (int)((old >> 16) & 255)) * coverage[0] / 255);
				out_green = (BYTE)(((old >> 8) & 255) + ((int)green - (int)((old >> 8) & 255)) * coverage[1] / 255);
				out_blue = (BYTE)((old & 255) + ((int)blue - (int)(old & 255)) * coverage[2] / 255);
				*pixel = 0xff000000U | (UINT32)out_red << 16 | (UINT32)out_green << 8 | out_blue;
			}
		}
		if (black_box)
			*black_box = bounds;
	}
	FREE(alpha);
	IDWriteGlyphRunAnalysis_Release(analysis);
	return result;
}
static HDC STDMETHODCALLTYPE target_dc(IDWriteBitmapRenderTarget *self) { return TARGET_OF(self)->dc; }
static FLOAT STDMETHODCALLTYPE target_get_ppd(IDWriteBitmapRenderTarget *self) { return TARGET_OF(self)->ppd; }
static HRESULT STDMETHODCALLTYPE target_set_ppd(IDWriteBitmapRenderTarget *self, FLOAT value) { TARGET_OF(self)->ppd = value; return S_OK; }
static HRESULT STDMETHODCALLTYPE target_get_transform(IDWriteBitmapRenderTarget *self, DWRITE_MATRIX *transform) { *transform = TARGET_OF(self)->transform; return S_OK; }
static HRESULT STDMETHODCALLTYPE target_set_transform(IDWriteBitmapRenderTarget *self, const DWRITE_MATRIX *transform)
{
	DWRITE_MATRIX identity = {1, 0, 0, 1, 0, 0};
	TARGET_OF(self)->transform = transform ? *transform : identity;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE target_size(IDWriteBitmapRenderTarget *self, SIZE *size)
{
	size->cx = (LONG)TARGET_OF(self)->width;
	size->cy = (LONG)TARGET_OF(self)->height;
	return S_OK;
}

static HRESULT make_target_bitmap(Target *target, UINT32 width, UINT32 height)
{
	BITMAPINFO info;
	void *bits = NULL;
	HBITMAP bitmap;
	memset(&info, 0, sizeof(info));
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = (LONG)width;
	info.bmiHeader.biHeight = -(LONG)height;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	bitmap = CreateDIBSection(target->dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	if (!bitmap || !bits)
		return E_OUTOFMEMORY;
	if (target->bitmap) {
		SelectObject(target->dc, bitmap);
		DeleteObject(target->bitmap);
	} else {
		target->previous = (HBITMAP)SelectObject(target->dc, bitmap);
	}
	target->bitmap = bitmap;
	target->bits = bits;
	target->width = width;
	target->height = height;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE target_resize(IDWriteBitmapRenderTarget *self, UINT32 width, UINT32 height)
{
	Target *target = TARGET_OF(self);
	if (width == target->width && height == target->height)
		return S_OK;
	return make_target_bitmap(target, width, height);
}

static void *Target_table_[IDWriteBitmapRenderTarget_methods];

static HRESULT STDMETHODCALLTYPE interop_create_target(IDWriteGdiInterop *self, HDC dc, UINT32 width, UINT32 height, IDWriteBitmapRenderTarget **result)
{
	Target *target;
	HRESULT status;
	if (!result)
		return E_POINTER;
	*result = NULL;
	if (!Target_table_[0]) {
		memcpy(Target_table_, IDWriteBitmapRenderTarget_table, sizeof(Target_table_));
		Target_table_[IDWriteBitmapRenderTarget_QueryInterface] = (void *)target_query;
		Target_table_[IDWriteBitmapRenderTarget_AddRef] = (void *)target_add_ref;
		Target_table_[IDWriteBitmapRenderTarget_Release] = (void *)target_release;
		Target_table_[IDWriteBitmapRenderTarget_DrawGlyphRun] = (void *)target_draw;
		Target_table_[IDWriteBitmapRenderTarget_GetMemoryDC] = (void *)target_dc;
		Target_table_[IDWriteBitmapRenderTarget_GetPixelsPerDip] = (void *)target_get_ppd;
		Target_table_[IDWriteBitmapRenderTarget_SetPixelsPerDip] = (void *)target_set_ppd;
		Target_table_[IDWriteBitmapRenderTarget_GetCurrentTransform] = (void *)target_get_transform;
		Target_table_[IDWriteBitmapRenderTarget_SetCurrentTransform] = (void *)target_set_transform;
		Target_table_[IDWriteBitmapRenderTarget_GetSize] = (void *)target_size;
		Target_table_[IDWriteBitmapRenderTarget_Resize] = (void *)target_resize;
	}
	target = ALLOC(sizeof(Target));
	if (!target)
		return E_OUTOFMEMORY;
	target->vtbl = (const IDWriteBitmapRenderTargetVtbl *)Target_table_;
	target->refs = 1;
	target->ppd = 1.0f;
	target->transform.m11 = target->transform.m22 = 1.0f;
	target->dc = CreateCompatibleDC(dc);
	if (!target->dc) {
		FREE(target);
		return E_FAIL;
	}
	status = make_target_bitmap(target, width, height);
	if (FAILED(status)) {
		target_release((IDWriteBitmapRenderTarget *)target);
		return status;
	}
	*result = (IDWriteBitmapRenderTarget *)target;
	return S_OK;
}
