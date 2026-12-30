/* How a DirectWrite text layout measures and breaks its lines. The exit code names the first check that failed. */
#define INITGUID
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwrite_2.h>

typedef HRESULT (WINAPI *create_function)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **);
static IDWriteFactory2 *factory;
static IDWriteTextFormat *format;

static IDWriteTextLayout *lay_out(const WCHAR *text, float width)
{
	IDWriteTextLayout *layout = NULL;
	return SUCCEEDED(IDWriteFactory2_CreateTextLayout(factory, text, (UINT32)lstrlenW(text), format, width, 400, &layout)) ? layout : NULL;
}

static DWRITE_TEXT_METRICS measured(const WCHAR *text, float width)
{
	DWRITE_TEXT_METRICS metrics = {0};
	IDWriteTextLayout *layout = lay_out(text, width);
	if (layout) {
		IDWriteTextLayout_GetMetrics(layout, &metrics);
		IDWriteTextLayout_Release(layout);
	}
	return metrics;
}

static BOOL near_to(float one, float other) { return one - other < 0.01f && other - one < 0.01f; }

/* An object in the text that can grow. */
static float object_width = 20;
static HRESULT STDMETHODCALLTYPE object_query(IDWriteInlineObject *self, REFIID iid, void **out) { *out = self; return S_OK; }
static ULONG STDMETHODCALLTYPE object_ref(IDWriteInlineObject *self) { return 1; }
static HRESULT STDMETHODCALLTYPE object_draw(IDWriteInlineObject *self, void *context, IDWriteTextRenderer *renderer, FLOAT x, FLOAT y, WINBOOL sideways,
	WINBOOL right_to_left, IUnknown *effect) { return S_OK; }
static HRESULT STDMETHODCALLTYPE object_metrics(IDWriteInlineObject *self, DWRITE_INLINE_OBJECT_METRICS *metrics)
{
	metrics->width = object_width;
	metrics->height = metrics->baseline = 10;
	metrics->supportsSideways = FALSE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE object_overhang(IDWriteInlineObject *self, DWRITE_OVERHANG_METRICS *metrics) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE object_breaks(IDWriteInlineObject *self, DWRITE_BREAK_CONDITION *before, DWRITE_BREAK_CONDITION *after)
{
	*before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
	return S_OK;
}
static IDWriteInlineObjectVtbl object_vtbl = {object_query, object_ref, object_ref, object_draw, object_metrics, object_overhang, object_breaks};
static IDWriteInlineObject object = {&object_vtbl};

static int check_lines(void)
{
	static const WCHAR *const texts[] = {L"Hello world ", L"The quick brown fox jumps   ", L"fi 0.1 + 0.2 = 0.3 \t"};
	DWRITE_TEXT_RANGE second = {1, 1};
	DWRITE_TEXT_METRICS before, after;
	IDWriteTextLayout *layout;
	float x, y, width;
	int index;
	/* A text laid out in the width it was told is one line, whatever white space ends it. */
	for (index = 0; index < 3; ++index) {
		before = measured(texts[index], 10000);
		after = measured(texts[index], before.width);
		if (before.width <= 0 || before.widthIncludingTrailingWhitespace <= before.width || after.lineCount != 1 || after.width != before.width)
			return 10 + index;
	}
	if (measured(L"one\n", 1000).lineCount != 2 || measured(L"one\r\ntwo", 1000).lineCount != 2)
		return 13;
	/* An object is asked for its size again each time the text is measured. */
	if (!(layout = lay_out(L"axb", 1000)) || FAILED(IDWriteTextLayout_SetInlineObject(layout, &object, second)))
		return 14;
	IDWriteTextLayout_GetMetrics(layout, &before);
	object_width = 50;
	IDWriteTextLayout_GetMetrics(layout, &after);
	if (!near_to(after.width, before.width + 30))
		return 15;
	IDWriteTextLayout_Release(layout);
	/* The narrowest a text can be is its longest word. */
	if (!(layout = lay_out(L"a wonderful day", 1000)) || FAILED(IDWriteTextLayout_DetermineMinWidth(layout, &width)) ||
		!near_to(width, measured(L"wonderful", 1000).width))
		return 16;
	IDWriteTextLayout_Release(layout);
	/* A tab reaches the next stop. */
	if (!(layout = lay_out(L"a\tb", 1000)) || FAILED(IDWriteTextLayout_SetIncrementalTabStop(layout, 90)))
		return 17;
	{
		DWRITE_HIT_TEST_METRICS hit;
		if (FAILED(IDWriteTextLayout_HitTestTextPosition(layout, 2, FALSE, &x, &y, &hit)) || !near_to(x, 90))
			return 18;
	}
	IDWriteTextLayout_Release(layout);
	return 0;
}

/* What a layout draws. */
static UINT32 runs, characters, lines_under, lines_across, signs, effects;
static HRESULT STDMETHODCALLTYPE draw_snapping(IDWriteTextRenderer *self, void *context, WINBOOL *disabled) { *disabled = FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE draw_transform(IDWriteTextRenderer *self, void *context, DWRITE_MATRIX *matrix) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE draw_scale(IDWriteTextRenderer *self, void *context, FLOAT *scale) { *scale = 1; return S_OK; }
static HRESULT STDMETHODCALLTYPE draw_glyphs(IDWriteTextRenderer *self, void *context, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN *run,
	const DWRITE_GLYPH_RUN_DESCRIPTION *description, IUnknown *effect)
{
	++runs;
	characters += description->stringLength;
	effects += effect != NULL;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE draw_under(IDWriteTextRenderer *self, void *context, FLOAT x, FLOAT y, const DWRITE_UNDERLINE *line, IUnknown *effect)
{
	lines_under += line->width > 0 && line->thickness > 0 && line->offset > 0;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE draw_across(IDWriteTextRenderer *self, void *context, FLOAT x, FLOAT y, const DWRITE_STRIKETHROUGH *line, IUnknown *effect)
{
	lines_across += line->width > 0 && line->offset < 0;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE draw_object(IDWriteTextRenderer *self, void *context, FLOAT x, FLOAT y, IDWriteInlineObject *drawn, WINBOOL sideways,
	WINBOOL right_to_left, IUnknown *effect) { ++signs; return S_OK; }
static HRESULT STDMETHODCALLTYPE draw_query(IDWriteTextRenderer *self, REFIID iid, void **out) { *out = self; return S_OK; }
static ULONG STDMETHODCALLTYPE draw_ref(IDWriteTextRenderer *self) { return 1; }
static IDWriteTextRendererVtbl draw_vtbl = {draw_query, draw_ref, draw_ref, draw_snapping, draw_transform, draw_scale, draw_glyphs, draw_under, draw_across, draw_object};
static IDWriteTextRenderer recorder = {&draw_vtbl};

static int check_drawing(void)
{
	static const DWRITE_TRIMMING by_character = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
	const DWRITE_TEXT_RANGE first = {0, 3}, last = {4, 3};
	DWRITE_HIT_TEST_METRICS boxes[4];
	DWRITE_CLUSTER_METRICS clusters[4];
	DWRITE_OVERHANG_METRICS ink;
	DWRITE_TRIMMING trimming;
	DWRITE_LINE_METRICS line;
	IDWriteInlineObject *sign = NULL, *kept = NULL;
	IDWriteTextLayout *layout = lay_out(L"one two", 1000);
	UINT32 count = 0;
	/* Each part of a text has its own lines and its own effect. */
	if (!layout || FAILED(IDWriteTextLayout_SetUnderline(layout, TRUE, first)) || FAILED(IDWriteTextLayout_SetStrikethrough(layout, TRUE, last)) ||
		FAILED(IDWriteTextLayout_SetDrawingEffect(layout, (IUnknown *)&object, last)) || FAILED(IDWriteTextLayout_Draw(layout, NULL, &recorder, 0, 0)))
		return 30;
	if (runs != 3 || characters != 7 || lines_under != 1 || lines_across != 1 || effects != 1 || signs)
		return 31;
	if (FAILED(IDWriteTextLayout_GetOverhangMetrics(layout, &ink)) || ink.right > -900 || ink.bottom > -300 || ink.left > 1 || ink.top > 0)
		return 32;
	IDWriteTextLayout_Release(layout);
	/* A pair of surrogates is one cluster. */
	if (!(layout = lay_out(L"a\xd83d\xde00", 1000)) || FAILED(IDWriteTextLayout_GetClusterMetrics(layout, clusters, 4, &count)) || count != 2 || clusters[1].length != 2)
		return 33;
	IDWriteTextLayout_Release(layout);
	/* A range on two lines has a box on each. */
	if (!(layout = lay_out(L"one\ntwo", 1000)) || FAILED(IDWriteTextLayout_HitTestTextRange(layout, 1, 5, 0, 0, boxes, 4, &count)) || count != 2 ||
		boxes[1].top <= boxes[0].top || boxes[1].left != 0)
		return 34;
	IDWriteTextLayout_Release(layout);
	/* A line that is too wide ends in the trimming sign and fits. */
	if (!(layout = lay_out(L"incomprehensibilities", 60)) || FAILED(IDWriteTextLayout_SetWordWrapping(layout, DWRITE_WORD_WRAPPING_NO_WRAP)) ||
		FAILED(IDWriteFactory2_CreateEllipsisTrimmingSign(factory, (IDWriteTextFormat *)layout, &sign)) || FAILED(IDWriteTextLayout_SetTrimming(layout, &by_character, sign)))
		return 35;
	characters = signs = 0;
	if (FAILED(IDWriteTextLayout_GetLineMetrics(layout, &line, 1, &count)) || !line.isTrimmed || line.length != 21 || FAILED(IDWriteTextLayout_Draw(layout, NULL, &recorder, 0, 0)) ||
		signs != 1 || !characters || characters >= 21)
		return 36;
	if (FAILED(IDWriteTextLayout_GetTrimming(layout, &trimming, &kept)) || kept != sign || trimming.granularity != DWRITE_TRIMMING_GRANULARITY_CHARACTER)
		return 37;
	return 0;
}

/* The ClearType settings of a display are what text on it is smoothed with, the documented defaults when there are none. */
static int check_smoothing(void)
{
	const DWORD gamma = 1400, contrast = 100, order = 2;
	IDWriteRenderingParams *params;
	HKEY key;
	if (FAILED(IDWriteFactory2_CreateRenderingParams(factory, &params)) || !near_to(IDWriteRenderingParams_GetGamma(params), 1.8f) ||
		!near_to(IDWriteRenderingParams_GetEnhancedContrast(params), 0.5f) || IDWriteRenderingParams_GetPixelGeometry(params) != DWRITE_PIXEL_GEOMETRY_RGB)
		return 40;
	IDWriteRenderingParams_Release(params);
	if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Avalon.Graphics\\DISPLAY1", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL))
		return 41;
	RegSetValueExW(key, L"GammaLevel", 0, REG_DWORD, (const BYTE *)&gamma, 4);
	RegSetValueExW(key, L"EnhancedContrastLevel", 0, REG_DWORD, (const BYTE *)&contrast, 4);
	RegSetValueExW(key, L"PixelStructure", 0, REG_DWORD, (const BYTE *)&order, 4);
	RegCloseKey(key);
	if (FAILED(IDWriteFactory2_CreateRenderingParams(factory, &params)))
		return 42;
	RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Avalon.Graphics");
	return near_to(IDWriteRenderingParams_GetGamma(params), 1.4f) && near_to(IDWriteRenderingParams_GetEnhancedContrast(params), 1) &&
		IDWriteRenderingParams_GetPixelGeometry(params) == DWRITE_PIXEL_GEOMETRY_BGR ? 0 : 43;
}

int raven_entry(void)
{
	create_function create = (create_function)GetProcAddress(LoadLibraryW(L"dwrite.dll"), "DWriteCreateFactory");
	int failed;
	if (!create || FAILED(create(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory2, (IUnknown **)&factory)) ||
		FAILED(IDWriteFactory2_CreateTextFormat(factory, L"Arial", NULL, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.3f,
			L"en-us", &format)))
		return 1;
	failed = check_lines();
	if (!failed)
		failed = check_drawing();
	if (!failed)
		failed = check_smoothing();
	ExitProcess((UINT)failed);
}
