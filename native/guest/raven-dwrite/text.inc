/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* ---- text formats, text layouts and the GDI bitmap render target ----
 *
 * A text format keeps the font and paragraph settings. A text layout breaks a string into lines, measures them with the design metrics
 * of the faces and draws each line as glyph runs through the program's own text renderer, which is how Windows draws. Characters the
 * font lacks come from the font the fallback maps them to, and the host tells the direction of each and joins the letters written from
 * the right, as it does for GDI. The layout is computed again whenever something it depends on changed. A bitmap render target is a
 * memory device context whose bitmap receives the glyph runs composed from the host's glyph textures. */

typedef struct {
	IDWriteFontFace *face;
	float size;
	UINT32 start, length, glyph_count;
	UINT16 *glyphs, *cluster_map;
	FLOAT *advances;
	/* Only a run with marks over its letters has offsets. */
	DWRITE_GLYPH_OFFSET *offsets;
	/* The left edge of the run on its line, and its bidirectional level: an odd one is written from the right. */
	float x;
	UINT32 level;
	float width, ascent, descent, gap;
	IDWriteInlineObject *inline_object;
} TextRun;

/* Characters drawn with one font at one size in one direction. The item is what the host tells of the direction (RavenTextItems). */
typedef struct {
	IDWriteFontFace *face;
	float size;
	UINT32 start, length, item;
} TextPiece;

#define ITEM_LEVEL(item) ((item) >> 16 & 0xff)
#define ITEM_RIGHT 0x1000000
/* A run numbers its clusters in 16 bits. */
#define PIECE_MOST 0xffff

typedef struct {
	TextPiece *items;
	UINT32 count, capacity;
} TextPieces;

/* A range of the text an inline object stands for: the program measures and draws it, the characters are not shown. */
typedef struct {
	IDWriteInlineObject *object;
	UINT32 start, length;
} InlineSpan;

typedef struct {
	UINT32 start, length, newline, trailing;
	float width, height, baseline;
	TextRun *runs;
	UINT32 run_count;
} TextLine;

typedef struct {
	const IDWriteTextLayoutVtbl *vtbl;
	LONG refs;
	WCHAR *text, *family, *locale;
	UINT32 length;
	float *sizes;
	UINT32 *weights, *styles;
	WCHAR **families;
	DWRITE_FONT_STRETCH stretch;
	DWRITE_TEXT_ALIGNMENT alignment;
	DWRITE_PARAGRAPH_ALIGNMENT paragraph;
	DWRITE_WORD_WRAPPING wrapping;
	DWRITE_READING_DIRECTION reading;
	DWRITE_FLOW_DIRECTION flow;
	float tab, max_width, max_height, ppd, line_spacing, line_baseline;
	DWRITE_LINE_SPACING_METHOD spacing_method;
	DWRITE_TRIMMING trimming;
	BOOL gdi_compatible, natural, is_layout, dirty;
	TextLine *lines;
	UINT32 line_count;
	float total_height, widest, widest_with_space;
	/* IDWriteTextFormat1: kept and answered back; lines break the same whatever they say. The fallback finds the fonts of the characters
	   the text's own lacks, the system's when there is none. */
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
	FREE(run->offsets);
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
		if (layout->fallback)
			IDWriteFontFallback_Release(layout->fallback);
		if (layout->families)
			for (index = 0; index < layout->length; ++index)
				FREE(layout->families[index]);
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
static HRESULT STDMETHODCALLTYPE tl_set_reading(IDWriteTextLayout *self, DWRITE_READING_DIRECTION value) { LAYOUT_OF(self)->reading = value; LAYOUT_OF(self)->dirty = TRUE; return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_flow(IDWriteTextLayout *self, DWRITE_FLOW_DIRECTION value) { LAYOUT_OF(self)->flow = value; return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_tab(IDWriteTextLayout *self, FLOAT value) { LAYOUT_OF(self)->tab = value; LAYOUT_OF(self)->dirty = TRUE; return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_trimming(IDWriteTextLayout *self, const DWRITE_TRIMMING *value, IDWriteInlineObject *sign)
{
	if (value)
		LAYOUT_OF(self)->trimming = *value;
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
	if (sign)
		*sign = NULL;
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
static HRESULT STDMETHODCALLTYPE tl_set_underline(IDWriteTextLayout *self, WINBOOL value, DWRITE_TEXT_RANGE range) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_strikethrough(IDWriteTextLayout *self, WINBOOL value, DWRITE_TEXT_RANGE range) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_effect(IDWriteTextLayout *self, IUnknown *effect, DWRITE_TEXT_RANGE range) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_set_locale(IDWriteTextLayout *self, const WCHAR *name, DWRITE_TEXT_RANGE range) { return S_OK; }

/* Per-position getters report the value at the position and the range it holds over. */
static HRESULT position_range(TextLayout *layout, UINT32 position, DWRITE_TEXT_RANGE *range)
{
	if (position >= layout->length)
		return E_INVALIDARG;
	if (range) {
		range->startPosition = position;
		range->length = layout->length - position;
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
static const WCHAR *family_at(const TextLayout *layout, UINT32 position) { return layout->families[position] ? layout->families[position] : layout->family; }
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
		*value = FALSE;
	return result;
}
static HRESULT STDMETHODCALLTYPE tl_get_effect_at(IDWriteTextLayout *self, UINT32 position, IUnknown **effect, DWRITE_TEXT_RANGE *range)
{
	HRESULT result = position_range(LAYOUT_OF(self), position, range);
	if (SUCCEEDED(result))
		*effect = NULL;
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

static const InlineSpan *span_at(const TextLayout *layout, UINT32 position)
{
	UINT32 index;
	for (index = 0; index < layout->span_count; ++index)
		if (position >= layout->spans[index].start && position - layout->spans[index].start < layout->spans[index].length)
			return &layout->spans[index];
	return NULL;
}

/* The text of a layout as a font fallback reads it. */
typedef struct {
	const IDWriteTextAnalysisSourceVtbl *vtbl;
	const TextLayout *layout;
} LayoutSource;

#define SOURCE_LAYOUT(self) (((LayoutSource *)(self))->layout)

static HRESULT STDMETHODCALLTYPE source_query(IDWriteTextAnalysisSource *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same_guid(iid, &IID_IUnknown) || same_guid(iid, &IID_IDWriteTextAnalysisSource)) {
		*out = self;
		return S_OK;
	}
	*out = NULL;
	return no_interface(iid);
}
static ULONG STDMETHODCALLTYPE source_add_ref(IDWriteTextAnalysisSource *self) { return 2; }
static ULONG STDMETHODCALLTYPE source_release(IDWriteTextAnalysisSource *self) { return 1; }
static HRESULT STDMETHODCALLTYPE source_text_at(IDWriteTextAnalysisSource *self, UINT32 position, const WCHAR **text, UINT32 *length)
{
	const TextLayout *layout = SOURCE_LAYOUT(self);
	*text = position < layout->length ? layout->text + position : NULL;
	*length = position < layout->length ? layout->length - position : 0;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE source_text_before(IDWriteTextAnalysisSource *self, UINT32 position, const WCHAR **text, UINT32 *length)
{
	const TextLayout *layout = SOURCE_LAYOUT(self);
	*text = position && position <= layout->length ? layout->text : NULL;
	*length = position && position <= layout->length ? position : 0;
	return S_OK;
}
static DWRITE_READING_DIRECTION STDMETHODCALLTYPE source_reading(IDWriteTextAnalysisSource *self) { return SOURCE_LAYOUT(self)->reading; }
static HRESULT STDMETHODCALLTYPE source_locale(IDWriteTextAnalysisSource *self, UINT32 position, UINT32 *length, const WCHAR **locale)
{
	const TextLayout *layout = SOURCE_LAYOUT(self);
	*length = position < layout->length ? layout->length - position : 0;
	*locale = layout->locale;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE source_numbers(IDWriteTextAnalysisSource *self, UINT32 position, UINT32 *length, IDWriteNumberSubstitution **substitution)
{
	const TextLayout *layout = SOURCE_LAYOUT(self);
	*length = position < layout->length ? layout->length - position : 0;
	*substitution = NULL;
	return S_OK;
}
static const IDWriteTextAnalysisSourceVtbl layout_source_vtbl = {source_query, source_add_ref, source_release, source_text_at, source_text_before,
	source_reading, source_locale, source_numbers};

static BOOL reads_from_right(const TextLayout *layout) { return layout->reading == DWRITE_READING_DIRECTION_RIGHT_TO_LEFT; }

static void free_pieces(TextPieces *pieces)
{
	UINT32 index;
	for (index = 0; index < pieces->count; ++index)
		IDWriteFontFace_Release(pieces->items[index].face);
	FREE(pieces->items);
}

/* Adds a piece, which keeps its own reference to the face. One that goes on where the last ended, with the same face, is part of it. */
static BOOL add_piece(TextPieces *pieces, IDWriteFontFace *face, float size, UINT32 start, UINT32 end, UINT32 item, BOOL joins)
{
	TextPiece *last = pieces->count ? &pieces->items[pieces->count - 1] : NULL;
	if (joins && last && last->face == face && last->size == size && last->item == item && end - last->start <= PIECE_MOST) {
		last->length = end - last->start;
		return TRUE;
	}
	if (pieces->count == pieces->capacity) {
		const UINT32 capacity = pieces->capacity ? pieces->capacity * 2 : 4;
		TextPiece *grown = pieces->items ? HeapReAlloc(GetProcessHeap(), 0, pieces->items, capacity * sizeof(TextPiece)) : ALLOC(capacity * sizeof(TextPiece));
		if (!grown)
			return FALSE;
		pieces->items = grown;
		pieces->capacity = capacity;
	}
	last = &pieces->items[pieces->count++];
	last->face = face;
	last->size = size;
	last->start = start;
	last->length = end - start;
	last->item = item;
	IDWriteFontFace_AddRef(face);
	return TRUE;
}

/* Whether the face has the character at a position, for each of [start, end). A character that shows nothing goes with the one before it. */
static void find_covered(const TextLayout *layout, IDWriteFontFace *face, UINT32 start, UINT32 end, BYTE *covered)
{
	BYTE has = TRUE;
	while (start < end) {
		UINT32 units, code = next_codepoint(layout->text + start, end - start, &units);
		UINT16 glyph = 0;
		if (code < 0x20 || (code >= 0x7f && code < 0xa0) || (code >= 0xd800 && code < 0xe000)) {
			has = TRUE;
		} else if (!format_control(code)) {
			/* The plain hyphen is drawn for the non-breaking one. */
			if (code == 0x2011)
				code = '-';
			has = SUCCEEDED(IDWriteFontFace_GetGlyphIndices(face, &code, 1, &glyph)) && glyph;
		}
		while (units--)
			covered[start++] = has;
	}
}

/* Pieces for the characters [start, end), which the text's own face lacks: with the fonts the fallback maps them to, or with the text's own,
 * which shows its missing glyph, where no font has them. */
static BOOL map_pieces(const TextLayout *layout, TextPieces *pieces, IDWriteFontFace *own, UINT32 start, UINT32 end, UINT32 item)
{
	LayoutSource source = {&layout_source_vtbl, layout};
	IDWriteFontFallback *fallback = layout->fallback ? layout->fallback : get_fallback();
	const float size = layout->sizes[start];
	while (start < end) {
		IDWriteFont *font = NULL;
		IDWriteFontFace *face = NULL;
		UINT32 length = 0;
		FLOAT scale = 1.0f;
		BOOL added;
		if (FAILED(IDWriteFontFallback_MapCharacters(fallback, (IDWriteTextAnalysisSource *)&source, start, end - start, get_collection(), family_at(layout, start),
				(DWRITE_FONT_WEIGHT)layout->weights[start], (DWRITE_FONT_STYLE)layout->styles[start], layout->stretch, &length, &font, &scale)))
			font = NULL;
		if (!length || length > end - start)
			length = end - start;
		while (length < end - start && format_control(layout->text[start + length]))
			++length;
		if (font) {
			if (FAILED(IDWriteFont_CreateFontFace(font, &face)))
				face = NULL;
			IDWriteFont_Release(font);
		}
		added = add_piece(pieces, face ? face : own, face && scale > 0 ? size * scale : size, start, start + length, item, !face);
		if (face)
			IDWriteFontFace_Release(face);
		if (!added)
			return FALSE;
		start += length;
	}
	return TRUE;
}

/* Whether two characters have the same font settings and stand for the same inline object, or for none. Each character of a range has its own
 * copy of the family's name. */
static BOOL same_settings(const TextLayout *layout, UINT32 a, UINT32 b)
{
	const WCHAR *family = family_at(layout, a), *other = family_at(layout, b);
	return layout->sizes[a] == layout->sizes[b] && layout->weights[a] == layout->weights[b] && layout->styles[a] == layout->styles[b] &&
		(family == other || wequal_fold(family, other)) && span_at(layout, a) == span_at(layout, b);
}

/* Divides the text where its font settings, its direction or the font that has its characters change. */
static BOOL find_pieces(const TextLayout *layout, TextPieces *pieces)
{
	UINT32 start, position;
	UINT32 *items = NULL;
	BYTE *covered = ALLOC(layout->length);
	BOOL result = covered != NULL, ordered = reads_from_right(layout);
	/* Only a text with characters from the Hebrew ones on can have some that are not seen in the order they are written in. */
	for (position = 0; position < layout->length && !ordered; ++position)
		ordered = layout->text[position] >= 0x590;
	if (ordered && (items = ALLOC(layout->length * sizeof(UINT32))) && !RavenTextItems(layout->text, layout->length, reads_from_right(layout), items)) {
		FREE(items);
		items = NULL;
	}
	for (start = 0; result && start < layout->length;) {
		UINT32 end = start + 1, stretch;
		const BOOL object = span_at(layout, start) != NULL;
		IDWriteFontFace *face = face_for(family_at(layout, start), (DWRITE_FONT_WEIGHT)layout->weights[start], layout->stretch, (DWRITE_FONT_STYLE)layout->styles[start]);
		while (end < layout->length && same_settings(layout, start, end))
			++end;
		if (!face) {
			start = end;
			continue;
		}
		if (object)
			memset(covered + start, TRUE, end - start);
		else
			find_covered(layout, face, start, end, covered);
		for (position = start; result && position < end; position = stretch) {
			const UINT32 item = items ? items[position] : 0;
			/* The two units of a character stay together. */
			for (stretch = position + 1; stretch < end && covered[stretch] == covered[position] && (object || !items || items[stretch] == item) &&
				stretch - position < (layout->text[stretch] >= 0xdc00 && layout->text[stretch] < 0xe000 ? PIECE_MOST : PIECE_MOST - 1);)
				++stretch;
			result = covered[position] ? add_piece(pieces, face, layout->sizes[position], position, stretch, item, position > start) :
				map_pieces(layout, pieces, face, position, stretch, item);
		}
		IDWriteFontFace_Release(face);
		start = end;
	}
	FREE(items);
	FREE(covered);
	return result;
}

/* The glyphs of the characters of a run, one for each, in the order they are written in. Returns how many there are; `silent` tells those
 * that take no room. */
static UINT32 plain_glyphs(const TextLayout *layout, TextRun *run, BYTE *silent)
{
	const WCHAR *text = layout->text + run->start;
	const UINT32 hyphen = '-';
	UINT32 position, glyph, count = 0;
	UINT32 *codepoints = ALLOC(run->length * sizeof(UINT32));
	if (!codepoints)
		return 0;
	for (position = 0; position < run->length;) {
		UINT32 units, code = next_codepoint(text + position, run->length - position, &units);
		/* A tab or a line break takes no glyph of its own: it is a space as wide as the text around it. */
		if (code == '\t' || code == '\n' || code == '\r')
			code = ' ';
		silent[count] = format_control(code) != 0;
		codepoints[count] = silent[count] ? ' ' : code;
		while (units--)
			run->cluster_map[position++] = (UINT16)count;
		++count;
	}
	IDWriteFontFace_GetGlyphIndices(run->face, codepoints, count, run->glyphs);
	/* A font without the non-breaking hyphen shows the plain one, which looks the same. */
	for (glyph = 0; glyph < count; ++glyph)
		if (codepoints[glyph] == 0x2011 && !run->glyphs[glyph])
			IDWriteFontFace_GetGlyphIndices(run->face, &hyphen, 1, &run->glyphs[glyph]);
	FREE(codepoints);
	return count;
}

/* The glyphs of a run written from the right as the host shapes it: letters joined to their neighbours, marks on their letters and brackets
 * turned round. A cluster is the characters one glyph stands for, with the marks over it. */
static UINT32 shaped_glyphs(const TextLayout *layout, TextRun *run, UINT32 item, BYTE *silent, BYTE *marks)
{
	enum { GLYPH_STARTS = 0x10000, GLYPH_MARK = 0x20000, GLYPH_HIDDEN = 0x40000 };
	const WCHAR *text = layout->text + run->start;
	UINT32 glyph, count;
	UINT32 *shapes = ALLOC(run->length * 3 * sizeof(UINT32));
	if (!shapes)
		return 0;
	count = RavenFontShape(FACE_OF(run->face)->data->host, text, run->length, item, shapes);
	for (glyph = 0; glyph < count; ++glyph) {
		const UINT32 *shape = &shapes[glyph * 3];
		const WCHAR first = text[shape[0]];
		UINT32 unit;
		run->glyphs[glyph] = (UINT16)shape[2];
		marks[glyph] = (shape[2] & GLYPH_MARK) != 0;
		/* Tabs and line breaks show nothing, but are as wide as a space. */
		silent[glyph] = marks[glyph] || ((shape[2] & GLYPH_HIDDEN) && first != '\t' && first != '\n' && first != '\r');
		if (shape[2] & GLYPH_STARTS)
			for (unit = 0; unit < shape[1]; ++unit)
				run->cluster_map[shape[0] + unit] = (UINT16)glyph;
	}
	FREE(shapes);
	return count;
}

/* Puts each mark over the middle of its letter. The run goes to the left, so the pen stands at the letter's left edge behind it. */
static BOOL place_marks(TextRun *run, const BYTE *marks, float scale)
{
	UINT32 glyph;
	float letter = 0;
	for (glyph = 0; glyph < run->glyph_count; ++glyph) {
		DWRITE_GLYPH_METRICS design;
		if (!marks[glyph]) {
			letter = run->advances[glyph];
			continue;
		}
		if (!run->offsets && !(run->offsets = ALLOC(run->glyph_count * sizeof(DWRITE_GLYPH_OFFSET))))
			return FALSE;
		if (SUCCEEDED(IDWriteFontFace_GetDesignGlyphMetrics(run->face, &run->glyphs[glyph], 1, &design, FALSE)))
			run->offsets[glyph].advanceOffset =
				((float)(design.leftSideBearing + (INT32)design.advanceWidth - design.rightSideBearing) * scale - letter) / 2;
	}
	return TRUE;
}

/* Builds a run of the characters [start, end) of a piece: glyphs, advances and the font's vertical metrics. A run that fails is freed. */
static BOOL build_run(const TextLayout *layout, const TextPiece *piece, UINT32 start, UINT32 end, TextRun *run)
{
	DWRITE_FONT_METRICS metrics;
	UINT32 glyph;
	BYTE *silent, *marks;
	float scale;
	const InlineSpan *span = span_at(layout, start);
	memset(run, 0, sizeof(*run));
	run->start = start;
	run->length = end - start;
	run->size = piece->size;
	run->level = ITEM_LEVEL(piece->item);
	run->face = piece->face;
	IDWriteFontFace_AddRef(run->face);
	run->glyphs = ALLOC(run->length * sizeof(UINT16));
	run->cluster_map = ALLOC(run->length * sizeof(UINT16));
	run->advances = ALLOC(run->length * sizeof(FLOAT));
	if (!run->glyphs || !run->cluster_map || !run->advances) {
		free_run(run);
		return FALSE;
	}
	if (span) {
		DWRITE_INLINE_OBJECT_METRICS object_metrics;
		if (FAILED(IDWriteInlineObject_GetMetrics(span->object, &object_metrics))) {
			free_run(run);
			return FALSE;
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
	silent = ALLOC(run->length * 2);
	if (!silent) {
		free_run(run);
		return FALSE;
	}
	marks = silent + run->length;
	run->glyph_count = piece->item & ITEM_RIGHT ? shaped_glyphs(layout, run, piece->item, silent, marks) : plain_glyphs(layout, run, silent);
	IDWriteFontFace_GetMetrics(run->face, &metrics);
	scale = run->size / (float)metrics.designUnitsPerEm;
	for (glyph = 0; glyph < run->glyph_count; ++glyph) {
		DWRITE_GLYPH_METRICS design;
		float advance;
		if (silent[glyph])
			continue;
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
	if (layout->gdi_compatible) {
		run->ascent = round_float(run->ascent * layout->ppd) / layout->ppd;
		run->descent = round_float(run->descent * layout->ppd) / layout->ppd;
		run->gap = round_float(run->gap * layout->ppd) / layout->ppd;
	}
	if (!run->glyph_count || !place_marks(run, marks, scale)) {
		FREE(silent);
		free_run(run);
		return FALSE;
	}
	FREE(silent);
	return TRUE;
}

/* The cluster of a run that begins at a unit: the unit past it, and the width of its glyphs. */
static UINT32 cluster_at(const TextRun *run, UINT32 unit, float *width)
{
	UINT32 next = unit + 1, glyph = run->cluster_map[unit], last;
	while (next < run->length && run->cluster_map[next] == run->cluster_map[unit])
		++next;
	last = next < run->length ? run->cluster_map[next] : run->glyph_count;
	for (*width = 0; glyph < last; ++glyph)
		*width += run->advances[glyph];
	return next;
}

/* The advance of each character of the text, which its lines break by: a cluster's belongs to its first. */
static float *find_advances(const TextLayout *layout, const TextPieces *pieces)
{
	float *advances = ALLOC((layout->length + 1) * sizeof(float));
	UINT32 index, unit;
	for (index = 0; advances && index < pieces->count; ++index) {
		const TextPiece *piece = &pieces->items[index];
		TextRun run;
		if (!build_run(layout, piece, piece->start, piece->start + piece->length, &run))
			continue;
		for (unit = 0; unit < run.length;) {
			const UINT32 first = unit;
			unit = cluster_at(&run, unit, &advances[piece->start + first]);
		}
		free_run(&run);
	}
	return advances;
}

/* Adds the run of the characters [start, end) of a piece to a line, which is as tall as its tallest run. */
static void add_run(const TextLayout *layout, TextLine *line, const TextPiece *piece, UINT32 start, UINT32 end)
{
	TextRun *grown = line->runs ? HeapReAlloc(GetProcessHeap(), 0, line->runs, (line->run_count + 1) * sizeof(TextRun)) : ALLOC(sizeof(TextRun));
	TextRun *run;
	float height;
	if (!grown)
		return;
	line->runs = grown;
	run = &grown[line->run_count];
	if (!build_run(layout, piece, start, end, run))
		return;
	++line->run_count;
	line->width += run->width;
	height = run->ascent + run->descent + run->gap;
	if (run->ascent > line->baseline)
		line->baseline = run->ascent;
	if (height > line->height)
		line->height = height;
}

/* Places the runs of a line from the left, in the order they are seen in: from the highest level down, each stretch of runs at that level
 * or above is turned round. The spaces at the end of a line that reads from the right hang over its left edge. */
static void place_runs(const TextLayout *layout, TextLine *line, float spaces)
{
	UINT32 *order = ALLOC(line->run_count * sizeof(UINT32));
	UINT32 index, level = 0;
	float pen = reads_from_right(layout) ? -spaces : 0;
	for (index = 0; index < line->run_count; ++index) {
		if (order)
			order[index] = index;
		if (line->runs[index].level > level)
			level = line->runs[index].level;
	}
	for (; order && level; --level)
		for (index = 0; index < line->run_count; ++index) {
			UINT32 first = index, last;
			while (index < line->run_count && line->runs[order[index]].level >= level)
				++index;
			for (last = index; first + 1 < last; ++first) {
				const UINT32 moved = order[first];
				order[first] = order[--last];
				order[last] = moved;
			}
		}
	for (index = 0; index < line->run_count; ++index) {
		TextRun *run = &line->runs[order ? order[index] : index];
		run->x = pen;
		pen += run->width;
	}
	FREE(order);
}

/* Does the character before `position` allow a line to end there? */
static BOOL can_break_after(const TextLayout *layout, UINT32 position)
{
	WCHAR c = layout->text[position];
	return c == ' ' || c == '\t' || c == '-' || c == 0x200b;
}

static void relayout(TextLayout *layout)
{
	UINT32 position = 0, capacity = 0, piece = 0;
	float limit = layout->wrapping == DWRITE_WORD_WRAPPING_NO_WRAP ? 3.4e38f : layout->max_width;
	TextPieces pieces = {0};
	float *advances = NULL;
	if (!layout->dirty)
		return;
	free_lines(layout);
	layout->dirty = FALSE;
	layout->total_height = layout->widest = layout->widest_with_space = 0;
	if (layout->length && (!find_pieces(layout, &pieces) || !(advances = find_advances(layout, &pieces)))) {
		free_pieces(&pieces);
		return;
	}
	while (position < layout->length || (!layout->line_count && !layout->length)) {
		UINT32 start = position, end = position, brk = 0, content_end, newline = 0, index, trailing = 0;
		float width = 0, last_break_width = 0, spaces = 0;
		TextLine *line;
		BOOL hard = FALSE;
		/* Find where the line ends: at a line break, or at the last break opportunity before the text overflows. */
		while (end < layout->length) {
			WCHAR c = layout->text[end];
			float advance = advances[end];
			if (c == '\r' || c == '\n') {
				hard = TRUE;
				break;
			}
			if (c == '\t' && layout->tab > 0)
				advance = layout->tab - (float)(int)(width / layout->tab) * layout->tab;
			/* What takes no room, as the rest of a cluster does, stays with the character before it. */
			if (advance > 0 && width + advance > limit && end > start && c != ' ' && c != '\t') {
				if (brk > start) {
					end = brk;
					width = last_break_width;
				}
				break;
			}
			width += advance;
			++end;
			if (can_break_after(layout, end - 1)) {
				brk = end;
				last_break_width = width;
			}
		}
		content_end = end;
		if (hard) {
			newline = (layout->text[end] == '\r' && end + 1 < layout->length && layout->text[end + 1] == '\n') ? 2 : 1;
		} else if (end < layout->length) {
			/* A wrapped line keeps the spaces that follow its last word. */
			while (end < layout->length && layout->text[end] == ' ')
				++end;
			content_end = end;
		}
		while (content_end > start && layout->text[content_end - 1] == ' ') {
			--content_end;
			++trailing;
		}
		if (layout->line_count == capacity) {
			TextLine *grown;
			capacity = capacity ? capacity * 2 : 8;
			grown = ALLOC(capacity * sizeof(TextLine));
			if (!grown)
				break;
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
		/* The runs of the line: the parts of the pieces that stand on it. */
		while (piece < pieces.count && pieces.items[piece].start + pieces.items[piece].length <= start)
			++piece;
		for (index = piece; index < pieces.count && pieces.items[index].start < end; ++index) {
			const TextPiece *whole = &pieces.items[index];
			const UINT32 first = whole->start > start ? whole->start : start, last = whole->start + whole->length < end ? whole->start + whole->length : end;
			const UINT32 base = reads_from_right(layout) ? ITEM_RIGHT | 0x10000 : 0;
			if (last > content_end && ITEM_LEVEL(whole->item) != ITEM_LEVEL(base)) {
				/* The spaces a line ends with run as the paragraph does, whatever the text before them. */
				TextPiece rest = *whole;
				rest.item = (whole->item & 0xffff) | base;
				if (first < content_end)
					add_run(layout, line, whole, first, content_end);
				add_run(layout, line, &rest, first > content_end ? first : content_end, last);
			} else {
				add_run(layout, line, whole, first, last);
			}
		}
		if (!line->height) {
			/* An empty line is as tall as the text's font. */
			TextRun probe;
			if (piece < pieces.count && pieces.items[piece].start <= start && build_run(layout, &pieces.items[piece], start, start + 1, &probe)) {
				line->baseline = probe.ascent;
				line->height = probe.ascent + probe.descent + probe.gap;
				free_run(&probe);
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
		/* Spaces at the end of a line do not count toward its width. */
		for (index = 0; index < trailing; ++index)
			spaces += advances[content_end + index];
		place_runs(layout, line, spaces);
		if (line->width > layout->widest_with_space)
			layout->widest_with_space = line->width;
		line->width -= spaces;
		if (layout->spacing_method == DWRITE_LINE_SPACING_METHOD_UNIFORM && layout->line_spacing > 0) {
			line->height = layout->line_spacing;
			line->baseline = layout->line_baseline;
		}
		if (line->width > layout->widest)
			layout->widest = line->width;
		layout->total_height += line->height;
		position = end + newline;
		if (hard && position >= layout->length)
			break;
		if (!layout->length)
			break;
	}
	FREE(advances);
	free_pieces(&pieces);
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
		metrics[index].trailingWhitespaceLength = line->trailing;
		metrics[index].newlineLength = line->newline;
		metrics[index].height = line->height;
		metrics[index].baseline = line->baseline;
		metrics[index].isTrimmed = FALSE;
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
static HRESULT STDMETHODCALLTYPE tl_overhang(IDWriteTextLayout *self, DWRITE_OVERHANG_METRICS *metrics)
{
	memset(metrics, 0, sizeof(*metrics));
	return S_OK;
}

/* The clusters in the order of the text: a character each, but for the letters drawn as one and the marks over a letter. */
static HRESULT STDMETHODCALLTYPE tl_clusters(IDWriteTextLayout *self, DWRITE_CLUSTER_METRICS *metrics, UINT32 max, UINT32 *count)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 line_index, total = 0;
	relayout(layout);
	for (line_index = 0; line_index < layout->line_count; ++line_index) {
		const TextLine *line = &layout->lines[line_index];
		UINT32 run_index;
		for (run_index = 0; run_index < line->run_count; ++run_index) {
			const TextRun *run = &line->runs[run_index];
			UINT32 unit, next;
			for (unit = 0; unit < run->length; unit = next) {
				float width;
				next = cluster_at(run, unit, &width);
				if (metrics && total < max) {
					const WCHAR c = layout->text[run->start + unit];
					DWRITE_CLUSTER_METRICS *item = &metrics[total];
					memset(item, 0, sizeof(*item));
					item->width = width;
					item->length = (UINT16)(next - unit);
					item->isWhitespace = c == ' ' || c == '\t';
					item->isNewline = c == '\n' || c == '\r';
					item->canWrapLineAfter = can_break_after(layout, run->start + next - 1);
					item->isRightToLeft = run->level & 1;
				}
				++total;
			}
		}
	}
	*count = total;
	return metrics && max < total ? E_NOT_SUFFICIENT_BUFFER : S_OK;
}

static HRESULT STDMETHODCALLTYPE tl_min_width(IDWriteTextLayout *self, FLOAT *width)
{
	TextLayout *layout = LAYOUT_OF(self);
	float best = 0, current = 0;
	UINT32 line_index;
	relayout(layout);
	for (line_index = 0; line_index < layout->line_count; ++line_index) {
		const TextLine *line = &layout->lines[line_index];
		UINT32 run_index;
		for (run_index = 0; run_index < line->run_count; ++run_index) {
			const TextRun *run = &line->runs[run_index];
			UINT32 unit = 0;
			while (unit < run->length) {
				const WCHAR c = layout->text[run->start + unit];
				float advance;
				unit = cluster_at(run, unit, &advance);
				if (c == ' ' || c == '\t') {
					current = 0;
				} else {
					current += advance;
					if (current > best)
						best = current;
				}
			}
		}
		current = 0;
	}
	*width = best;
	return S_OK;
}

/* The next cluster of a run from a unit on, as a cell of the line: the characters it stands for and the place it is seen at. `before` is the
 * width of the clusters before it. Returns the unit past it. */
static UINT32 next_cell(const TextLayout *layout, const TextLine *line, const TextRun *run, UINT32 unit, float *before, DWRITE_HIT_TEST_METRICS *cell)
{
	const float left = alignment_offset(layout, line->width) + run->x;
	const UINT32 next = cluster_at(run, unit, &cell->width);
	cell->textPosition = run->start + unit;
	cell->length = next - unit;
	cell->left = run->level & 1 ? left + run->width - *before - cell->width : left + *before;
	cell->bidiLevel = run->level;
	*before += cell->width;
	return next;
}

/* The line of a text position and the cell of its character, or the place past the text of the line. */
static BOOL locate_position(TextLayout *layout, UINT32 position, UINT32 *line_index, DWRITE_HIT_TEST_METRICS *cell)
{
	UINT32 index;
	relayout(layout);
	memset(cell, 0, sizeof(*cell));
	for (index = 0; index < layout->line_count; ++index) {
		const TextLine *line = &layout->lines[index];
		if (position < line->start + line->length + line->newline || index + 1 == layout->line_count) {
			float end = 0;
			UINT32 run_index;
			*line_index = index;
			for (run_index = 0; run_index < line->run_count; ++run_index) {
				const TextRun *run = &line->runs[run_index];
				float before = 0;
				UINT32 unit = 0;
				while (unit < run->length) {
					unit = next_cell(layout, line, run, unit, &before, cell);
					if (position >= cell->textPosition && position - cell->textPosition < cell->length)
						return TRUE;
				}
				if (reads_from_right(layout) ? run->x < end : run->x + run->width > end)
					end = reads_from_right(layout) ? run->x : run->x + run->width;
			}
			memset(cell, 0, sizeof(*cell));
			cell->textPosition = position;
			cell->length = 1;
			cell->left = alignment_offset(layout, line->width) + end;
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
		/* The leftmost cell that ends past the point. There is none behind the text, where a line that reads from the right begins: its
		 * rightmost cell stands for that place. */
		const TextLine *line = &layout->lines[found];
		float right = alignment_offset(layout, line->width);
		UINT32 run_index;
		top = line_top(layout, found);
		for (run_index = 0; run_index < line->run_count; ++run_index) {
			const TextRun *run = &line->runs[run_index];
			float before = 0;
			UINT32 unit = 0;
			while (unit < run->length) {
				DWRITE_HIT_TEST_METRICS cell = {0};
				BOOL past;
				unit = next_cell(layout, line, run, unit, &before, &cell);
				past = x < cell.left + cell.width;
				if (past ? !*inside || cell.left < metrics->left : !*inside && reads_from_right(layout) && (!metrics->length || cell.left > metrics->left))
					*metrics = cell;
				*inside |= past;
				if (cell.left + cell.width > right)
					right = cell.left + cell.width;
			}
		}
		metrics->top = top;
		metrics->height = line->height;
		if (metrics->length) {
			const float middle = metrics->left + metrics->width / 2;
			metrics->isText = TRUE;
			*trailing = metrics->bidiLevel & 1 ? x < middle : x >= middle;
			*inside = *inside && x >= metrics->left && y >= top && y < top + line->height;
			return S_OK;
		}
		metrics->textPosition = line->start + line->length;
		metrics->left = right;
		*trailing = TRUE;
	}
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE tl_hit_position(IDWriteTextLayout *self, UINT32 position, WINBOOL trailing, FLOAT *x, FLOAT *y, DWRITE_HIT_TEST_METRICS *metrics)
{
	TextLayout *layout = LAYOUT_OF(self);
	DWRITE_HIT_TEST_METRICS cell;
	UINT32 line_index = 0;
	if (!locate_position(layout, position, &line_index, &cell))
		return E_FAIL;
	/* A character written from the right begins at its right edge. */
	*x = cell.left + ((cell.bidiLevel & 1) != (trailing != 0) ? cell.width : 0);
	*y = line_top(layout, line_index);
	if (metrics) {
		*metrics = cell;
		metrics->top = *y;
		metrics->height = layout->lines[line_index].height;
		metrics->isText = TRUE;
	}
	return S_OK;
}
/* One box around the characters of the range that stand on its first line, up to the width of the text when the range goes on below. */
static HRESULT STDMETHODCALLTYPE tl_hit_range(IDWriteTextLayout *self, UINT32 position, UINT32 length, FLOAT x, FLOAT y, DWRITE_HIT_TEST_METRICS *metrics, UINT32 max, UINT32 *count)
{
	TextLayout *layout = LAYOUT_OF(self);
	DWRITE_HIT_TEST_METRICS cell;
	const TextLine *line;
	const UINT32 end = position < layout->length && length < layout->length - position ? position + length : layout->length;
	UINT32 line_index = 0, run_index;
	float left, right;
	*count = 1;
	if (!locate_position(layout, position, &line_index, &cell))
		return E_FAIL;
	if (!metrics || !max)
		return metrics ? E_NOT_SUFFICIENT_BUFFER : S_OK;
	line = &layout->lines[line_index];
	left = cell.left;
	right = cell.left + cell.width;
	for (run_index = 0; run_index < line->run_count; ++run_index) {
		const TextRun *run = &line->runs[run_index];
		float before = 0;
		UINT32 unit = 0;
		while (unit < run->length) {
			unit = next_cell(layout, line, run, unit, &before, &cell);
			if (cell.textPosition + cell.length <= position || cell.textPosition >= end)
				continue;
			if (cell.left < left)
				left = cell.left;
			if (cell.left + cell.width > right)
				right = cell.left + cell.width;
		}
	}
	if (end > line->start + line->length + line->newline)
		right = layout->widest;
	memset(&metrics[0], 0, sizeof(metrics[0]));
	metrics[0].textPosition = position;
	metrics[0].length = length;
	metrics[0].left = x + left;
	metrics[0].top = y + line_top(layout, line_index);
	metrics[0].width = right - left;
	metrics[0].height = line->height;
	metrics[0].isText = TRUE;
	return S_OK;
}

/* Draws each line as a glyph run through the program's renderer. */
static HRESULT STDMETHODCALLTYPE tl_draw(IDWriteTextLayout *self, void *context, IDWriteTextRenderer *renderer, FLOAT origin_x, FLOAT origin_y)
{
	TextLayout *layout = LAYOUT_OF(self);
	UINT32 line_index;
	float top;
	relayout(layout);
	top = origin_y + paragraph_offset(layout);
	for (line_index = 0; line_index < layout->line_count; ++line_index) {
		const TextLine *line = &layout->lines[line_index];
		const float pen = origin_x + alignment_offset(layout, line->width);
		UINT32 run_index;
		for (run_index = 0; run_index < line->run_count; ++run_index) {
			const TextRun *run = &line->runs[run_index];
			const float left = pen + run->x;
			DWRITE_GLYPH_RUN glyph_run;
			DWRITE_GLYPH_RUN_DESCRIPTION description;
			HRESULT result;
			if (run->inline_object) {
				if (run->width > 0 && FAILED(result = renderer->lpVtbl->DrawInlineObject(renderer, context, left, top + line->baseline - run->ascent,
					run->inline_object, FALSE, run->level & 1, NULL)))
					return result;
				continue;
			}
			memset(&glyph_run, 0, sizeof(glyph_run));
			glyph_run.fontFace = run->face;
			glyph_run.fontEmSize = run->size;
			glyph_run.glyphCount = run->glyph_count;
			glyph_run.glyphIndices = run->glyphs;
			glyph_run.glyphAdvances = run->advances;
			glyph_run.glyphOffsets = run->offsets;
			glyph_run.bidiLevel = run->level;
			description.localeName = layout->locale;
			description.string = layout->text + run->start;
			description.stringLength = run->length;
			description.clusterMap = run->cluster_map;
			description.textPosition = run->start;
			/* A run written from the right is drawn from its right end. */
			result = renderer->lpVtbl->DrawGlyphRun(renderer, context, run->level & 1 ? left + run->width : left, top + line->baseline,
				layout->gdi_compatible && !layout->natural ? DWRITE_MEASURING_MODE_GDI_CLASSIC : layout->gdi_compatible ? DWRITE_MEASURING_MODE_GDI_NATURAL : DWRITE_MEASURING_MODE_NATURAL,
				&glyph_run, &description, NULL);
			if (FAILED(result))
				return result;
		}
		top += line->height;
	}
	return S_OK;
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
	SET(GetUnderline, tl_get_underline_at); SET(GetStrikethrough, tl_get_underline_at); SET(GetDrawingEffect, tl_get_effect_at);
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
	if (!layout->text || !layout->family || !layout->locale || !layout->sizes || !layout->weights || !layout->styles || !layout->families) {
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
	layout->tab = 0;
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
	memset(overhangs, 0, sizeof(*overhangs));
	return S_OK;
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
