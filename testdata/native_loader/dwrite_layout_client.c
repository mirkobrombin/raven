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
	return 0;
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
	ExitProcess((UINT)failed);
}
