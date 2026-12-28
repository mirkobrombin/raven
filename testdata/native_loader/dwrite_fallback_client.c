/* The characters a text's font lacks in a text layout: Courier New has no Arabic, so those letters come from the font the fallback maps them
   to, joined and from the right, while the others keep theirs. What a renderer is given, the clusters, the hit tests, a program's own
   fallback and a character no font has. The exit code names the first check that failed; 77 where no installed font has Arabic. */
#define INITGUID
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwrite_3.h>

typedef HRESULT (WINAPI *create_function)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **);

/* The glyph runs a layout draws. */
typedef struct {
	IDWriteFontFace *face;
	float x, size, width;
	UINT32 start, length, count, level;
	UINT16 glyphs[32];
	float advances[32];
	BOOL offsets;
} Drawn;
static Drawn drawn[8];
static UINT32 drawn_count;

static HRESULT STDMETHODCALLTYPE renderer_query(IDWriteTextRenderer *self, REFIID iid, void **out) { *out = self; return S_OK; }
static ULONG STDMETHODCALLTYPE renderer_ref(IDWriteTextRenderer *self) { return 1; }
static HRESULT STDMETHODCALLTYPE renderer_snapping(IDWriteTextRenderer *self, void *context, WINBOOL *disabled) { *disabled = FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE renderer_transform(IDWriteTextRenderer *self, void *context, DWRITE_MATRIX *matrix)
{
	matrix->m11 = matrix->m22 = 1;
	matrix->m12 = matrix->m21 = matrix->dx = matrix->dy = 0;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE renderer_scale(IDWriteTextRenderer *self, void *context, FLOAT *pixels) { *pixels = 1; return S_OK; }
static HRESULT STDMETHODCALLTYPE renderer_run(IDWriteTextRenderer *self, void *context, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN *run,
	const DWRITE_GLYPH_RUN_DESCRIPTION *description, IUnknown *effect)
{
	Drawn *to = &drawn[drawn_count];
	if (drawn_count == 8 || run->glyphCount > 32)
		return E_FAIL;
	++drawn_count;
	to->face = run->fontFace;
	to->x = x;
	to->size = run->fontEmSize;
	to->width = 0;
	to->start = description->textPosition;
	to->length = description->stringLength;
	to->count = run->glyphCount;
	to->level = run->bidiLevel;
	to->offsets = run->glyphOffsets != NULL;
	for (UINT32 index = 0; index < run->glyphCount; ++index) {
		to->glyphs[index] = run->glyphIndices[index];
		to->advances[index] = run->glyphAdvances[index];
		to->width += run->glyphAdvances[index];
	}
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE renderer_underline(IDWriteTextRenderer *self, void *context, FLOAT x, FLOAT y, const DWRITE_UNDERLINE *line, IUnknown *effect) { return S_OK; }
static HRESULT STDMETHODCALLTYPE renderer_strike(IDWriteTextRenderer *self, void *context, FLOAT x, FLOAT y, const DWRITE_STRIKETHROUGH *line, IUnknown *effect) { return S_OK; }
static HRESULT STDMETHODCALLTYPE renderer_object(IDWriteTextRenderer *self, void *context, FLOAT x, FLOAT y, IDWriteInlineObject *object, WINBOOL sideways,
	WINBOOL right, IUnknown *effect) { return S_OK; }
static IDWriteTextRendererVtbl renderer_vtbl = {renderer_query, renderer_ref, renderer_ref, renderer_snapping, renderer_transform, renderer_scale, renderer_run,
	renderer_underline, renderer_strike, renderer_object};
static IDWriteTextRenderer renderer = {&renderer_vtbl};

static IDWriteFactory2 *factory;
static IDWriteTextFormat *format;

/* Lays a text out and draws it with its left edge at 100. */
static IDWriteTextLayout *lay_out(const WCHAR *text, float width)
{
	IDWriteTextLayout *layout = NULL;
	drawn_count = 0;
	if (FAILED(IDWriteFactory2_CreateTextLayout(factory, text, (UINT32)lstrlenW(text), format, width, 100.0f, &layout)) ||
		FAILED(IDWriteTextLayout_Draw(layout, NULL, &renderer, 100.0f, 0.0f)))
		return NULL;
	return layout;
}

static BOOL close_to(float a, float b) { return a - b < 0.01f && b - a < 0.01f; }

static UINT16 glyph_of(IDWriteFontFace *face, UINT32 character)
{
	UINT16 glyph = 0;
	return SUCCEEDED(IDWriteFontFace_GetGlyphIndices(face, &character, 1, &glyph)) ? glyph : 0;
}

/* The run that begins at a character. */
static const Drawn *run_at(UINT32 start)
{
	for (UINT32 index = 0; index < drawn_count; ++index)
		if (drawn[index].start == start)
			return &drawn[index];
	return NULL;
}

/* The text a font fallback is asked about. */
static const WCHAR letter[] = L"\x0645";
static HRESULT STDMETHODCALLTYPE source_query(IDWriteTextAnalysisSource *self, REFIID iid, void **out) { *out = self; return S_OK; }
static ULONG STDMETHODCALLTYPE source_ref(IDWriteTextAnalysisSource *self) { return 1; }
static HRESULT STDMETHODCALLTYPE source_text(IDWriteTextAnalysisSource *self, UINT32 at, const WCHAR **out, UINT32 *length) { *out = at ? NULL : letter; *length = !at; return S_OK; }
static HRESULT STDMETHODCALLTYPE source_before(IDWriteTextAnalysisSource *self, UINT32 at, const WCHAR **out, UINT32 *length) { *out = NULL; *length = 0; return S_OK; }
static DWRITE_READING_DIRECTION STDMETHODCALLTYPE source_direction(IDWriteTextAnalysisSource *self) { return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT; }
static HRESULT STDMETHODCALLTYPE source_locale(IDWriteTextAnalysisSource *self, UINT32 at, UINT32 *length, const WCHAR **name) { *name = L"en-us"; *length = 1; return S_OK; }
static HRESULT STDMETHODCALLTYPE source_numbers(IDWriteTextAnalysisSource *self, UINT32 at, UINT32 *length, IDWriteNumberSubstitution **out) { *out = NULL; *length = 1; return S_OK; }
static IDWriteTextAnalysisSourceVtbl source_vtbl = {source_query, source_ref, source_ref, source_text, source_before, source_direction, source_locale, source_numbers};
static IDWriteTextAnalysisSource source = {&source_vtbl};

/* The family the system fallback has Arabic from. */
static BOOL arabic_family(WCHAR *name, UINT32 size)
{
	IDWriteFontFallback *fallback = NULL;
	IDWriteFont *font = NULL;
	IDWriteFontFamily *family = NULL;
	IDWriteLocalizedStrings *names = NULL;
	UINT32 length = 0;
	FLOAT scale = 0;
	return SUCCEEDED(IDWriteFactory2_GetSystemFontFallback(factory, &fallback)) && SUCCEEDED(IDWriteFontFallback_MapCharacters(fallback, &source, 0, 1, NULL,
		L"Courier New", DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, &length, &font, &scale)) && font &&
		SUCCEEDED(IDWriteFont_GetFontFamily(font, &family)) && SUCCEEDED(IDWriteFontFamily_GetFamilyNames(family, &names)) &&
		SUCCEEDED(IDWriteLocalizedStrings_GetString(names, 0, name, size));
}

int raven_entry(void)
{
	static const WCHAR greeting[] = L"\x0645\x0631\x062d\x0628\x0627 English";
	static const UINT32 joined[] = {0xfee3, 0xfeae, 0xfea3, 0xfe92, 0xfe8e};
	static DWRITE_CLUSTER_METRICS clusters[32];
	static DWRITE_HIT_TEST_METRICS cell;
	static WCHAR family[128], many[70001];
	create_function create = (create_function)GetProcAddress(LoadLibraryW(L"dwrite.dll"), "DWriteCreateFactory");
	IDWriteTextLayout *layout;
	const Drawn *arabic, *english;
	WINBOOL trailing, inside;
	UINT32 count = 0, index, units = 0;
	float x, y, word, english_width;
	if (!create || FAILED(create(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory2, (IUnknown **)&factory)) ||
		FAILED(IDWriteFactory2_CreateTextFormat(factory, L"Courier New", NULL, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
			20.0f, L"en-us", &format)))
		return 1;
	/* Text the font has is one run, as wide as its letters, from the left. */
	if (!(layout = lay_out(L"English", 1000.0f)) || drawn_count != 1 || drawn[0].level || drawn[0].count != 7 || !close_to(drawn[0].x, 100.0f) || drawn[0].offsets)
		return 2;
	if (glyph_of(drawn[0].face, 0x0645) || !arabic_family(family, 128))
		return 77;
	english_width = drawn[0].advances[0];
	IDWriteTextLayout_Release(layout);

	/* The letters it lacks have glyphs of another font, and the others keep theirs. */
	if (!(layout = lay_out(greeting, 1000.0f)) || !(arabic = run_at(0)) || arabic->length != 5 || arabic->count != 5)
		return 3;
	for (index = 0; index < drawn_count; ++index)
		for (UINT32 glyph = 0; glyph < drawn[index].count; ++glyph)
			if (!drawn[index].glyphs[glyph])
				return 4;
	english = &drawn[drawn_count - 1];
	if (english->start + english->length != 13 || english->level || !glyph_of(arabic->face, 0x0645) || glyph_of(english->face, 0x0645) ||
		english->glyphs[english->count - 1] != glyph_of(english->face, 'h'))
		return 5;
	/* They run from the right, so the pen begins at the right end of the word, and take the forms they have beside each other. */
	word = arabic->width;
	if (arabic->level != 1 || !close_to(arabic->x, 100.0f + word) || english->x < arabic->x)
		return 6;
	for (index = 0; index < 5; ++index)
		if (glyph_of(arabic->face, joined[index]) && arabic->glyphs[index] != glyph_of(arabic->face, joined[index]))
			return 7;
	/* The clusters come in the order of the text. */
	if (FAILED(IDWriteTextLayout_GetClusterMetrics(layout, clusters, 32, &count)) || count != 13)
		return 8;
	for (index = 0; index < count; ++index) {
		units += clusters[index].length;
		if (clusters[index].isRightToLeft != (index < 5) || clusters[index].isWhitespace != (index == 5))
			return 9;
	}
	if (units != 13 || !close_to(clusters[0].width, arabic->advances[0]))
		return 10;
	/* The first letter begins at the right edge of the word and the last ends at its left one. */
	if (FAILED(IDWriteTextLayout_HitTestTextPosition(layout, 0, FALSE, &x, &y, &cell)) || !close_to(x, word) || cell.bidiLevel != 1 ||
		FAILED(IDWriteTextLayout_HitTestTextPosition(layout, 4, TRUE, &x, &y, &cell)) || !close_to(x, 0.0f))
		return 11;
	if (FAILED(IDWriteTextLayout_HitTestPoint(layout, word - 0.5f, 5.0f, &trailing, &inside, &cell)) || cell.textPosition != 0 || trailing || !inside ||
		FAILED(IDWriteTextLayout_HitTestPoint(layout, 0.5f, 5.0f, &trailing, &inside, &cell)) || cell.textPosition != 4 || !trailing || !inside)
		return 12;
	if (FAILED(IDWriteTextLayout_HitTestTextRange(layout, 0, 5, 0.0f, 0.0f, &cell, 1, &count)) || !close_to(cell.left, 0.0f) || !close_to(cell.width, word) ||
		FAILED(IDWriteTextLayout_HitTestTextRange(layout, 0, 0xffffffff, 0.0f, 0.0f, &cell, 1, &count)) || cell.width < word + 7 * 10.0f)
		return 13;
	/* In a paragraph that reads from the right the word stands behind the English one. */
	if (FAILED(IDWriteTextLayout_SetReadingDirection(layout, DWRITE_READING_DIRECTION_RIGHT_TO_LEFT)))
		return 14;
	drawn_count = 0;
	if (FAILED(IDWriteTextLayout_Draw(layout, NULL, &renderer, 100.0f, 0.0f)) || !(arabic = run_at(0)) || drawn[drawn_count - 1].level != 2 ||
		!close_to(drawn[drawn_count - 1].x, 100.0f) || arabic->x < 100.0f + drawn[drawn_count - 1].width + arabic->width)
		return 15;
	IDWriteTextLayout_Release(layout);

	/* Lam and alef are drawn as one letter, and a mark stands over its letter without a width: a cluster of two each. */
	if (!(layout = lay_out(L"\x0644\x0627", 1000.0f)) || FAILED(IDWriteTextLayout_GetClusterMetrics(layout, clusters, 32, &count)))
		return 16;
	if (glyph_of(drawn[0].face, 0xfefb) && (count != 1 || clusters[0].length != 2 || drawn[0].count != 1 || drawn[0].glyphs[0] != glyph_of(drawn[0].face, 0xfefb)))
		return 17;
	IDWriteTextLayout_Release(layout);
	if (!(layout = lay_out(L"\x0628\x064e", 1000.0f)) || FAILED(IDWriteTextLayout_GetClusterMetrics(layout, clusters, 32, &count)))
		return 18;
	if (glyph_of(drawn[0].face, 0x064e) && (count != 1 || clusters[0].length != 2 || drawn[0].count != 2 || drawn[0].advances[1] != 0 || !drawn[0].offsets))
		return 19;
	IDWriteTextLayout_Release(layout);

	/* Each word of a wrapped line begins at its left edge; the space the line ends with hangs behind it. */
	if (!(layout = lay_out(L"\x0645\x0631\x062d\x0628\x0627 \x0645\x0631\x062d\x0628\x0627", word + 1.0f)) || !(arabic = run_at(0)) || !(english = run_at(6)) ||
		!close_to(arabic->x, 100.0f + word) || !close_to(english->x, 100.0f + word))
		return 20;
	IDWriteTextLayout_Release(layout);

	/* A program's own fallback, set on a layout that was drawn before, gives the font and its scale; without one the system's is back. */
	{
		const DWRITE_UNICODE_RANGE range = {0x0600, 0x06ff};
		const WCHAR *names[1] = {family};
		IDWriteFontFallbackBuilder *builder = NULL;
		IDWriteFontFallback *own = NULL;
		IDWriteTextLayout2 *layout2 = NULL;
		if (!(layout = lay_out(greeting, 1000.0f)) || FAILED(IDWriteTextLayout_QueryInterface(layout, &IID_IDWriteTextLayout2, (void **)&layout2)) ||
			FAILED(IDWriteFactory2_CreateFontFallbackBuilder(factory, &builder)) ||
			FAILED(IDWriteFontFallbackBuilder_AddMapping(builder, &range, 1, names, 1, NULL, NULL, NULL, 0.5f)) ||
			FAILED(IDWriteFontFallbackBuilder_CreateFontFallback(builder, &own)))
			return 21;
		drawn_count = 0;
		if (FAILED(IDWriteTextLayout2_SetFontFallback(layout2, own)) || FAILED(IDWriteTextLayout_Draw(layout, NULL, &renderer, 100.0f, 0.0f)) ||
			!(arabic = run_at(0)) || !close_to(arabic->size, 10.0f) || !close_to(drawn[drawn_count - 1].size, 20.0f))
			return 22;
		drawn_count = 0;
		if (FAILED(IDWriteTextLayout2_SetFontFallback(layout2, NULL)) || FAILED(IDWriteTextLayout_Draw(layout, NULL, &renderer, 100.0f, 0.0f)) ||
			!(arabic = run_at(0)) || !close_to(arabic->size, 20.0f) || !close_to(arabic->width, word))
			return 23;
	}

	/* A character no font has shows the missing glyph of the text's font, one for its two units. */
	if (!(layout = lay_out(L"a\xdbff\xdffd" L"b", 1000.0f)) || drawn_count != 1 || drawn[0].count != 3 || !drawn[0].glyphs[0] || drawn[0].glyphs[1] || !drawn[0].glyphs[2] ||
		FAILED(IDWriteTextLayout_GetClusterMetrics(layout, clusters, 32, &count)) || count != 3 || clusters[1].length != 2)
		return 24;
	IDWriteTextLayout_Release(layout);

	/* Letters stay joined when the program names their font for a range of the text. */
	{
		const DWRITE_TEXT_RANGE whole = {0, 13};
		if (!(layout = lay_out(greeting, 1000.0f)) || FAILED(IDWriteTextLayout_SetFontFamilyName(layout, L"Courier New", whole)))
			return 25;
		drawn_count = 0;
		if (FAILED(IDWriteTextLayout_Draw(layout, NULL, &renderer, 100.0f, 0.0f)) || !(arabic = run_at(0)) || arabic->length != 5 || !close_to(arabic->width, word))
			return 26;
		IDWriteTextLayout_Release(layout);
	}

	/* A text longer than a run's 16-bit cluster numbers reach is measured to its end: ten letters fit on each line, and one is left. */
	for (index = 0; index < 70001; ++index)
		many[index] = 'a';
	if (FAILED(IDWriteFactory2_CreateTextLayout(factory, many, 70001, format, english_width * 10.5f, 100.0f, &layout)))
		return 27;
	IDWriteTextLayout_GetLineMetrics(layout, NULL, 0, &count);
	if (count != 7001)
		return 28;
	return 0;
}
