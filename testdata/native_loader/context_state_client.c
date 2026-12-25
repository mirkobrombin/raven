/* The less usual state of a device context: the meta region, the rectangle drawn in, the colour adjustment, the virtual resolution and the
 * kerning pairs of a font, and the Uniscribe calls that place glyphs. The exit code is the line of the first check that failed. */
#include <windows.h>
#include <usp10.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static int same(const RECT *box, LONG left, LONG top, LONG right, LONG bottom)
{
	return box->left == left && box->top == top && box->right == right && box->bottom == bottom;
}

static int meta_region(HDC dc)
{
	const HRGN region = CreateRectRgn(0, 0, 1, 1), clip = CreateRectRgn(10, 10, 60, 60);
	RECT box;
	const int saved = SaveDC(dc);
	CHECK(SetMetaRgn(dc) == SIMPLEREGION && GetMetaRgn(dc, region) == 0);
	CHECK(SelectClipRgn(dc, clip) == SIMPLEREGION && SetMetaRgn(dc) == SIMPLEREGION);
	CHECK(GetClipRgn(dc, region) == 0 && GetMetaRgn(dc, region) == 1);
	CHECK(GetRgnBox(region, &box) == SIMPLEREGION && same(&box, 10, 10, 60, 60));
	CHECK(GetClipBox(dc, &box) == SIMPLEREGION && same(&box, 10, 10, 60, 60));
	/* The clipping narrows the meta region, and taking it away leaves that. */
	CHECK(IntersectClipRect(dc, 0, 0, 30, 30) != ERROR);
	CHECK(GetClipBox(dc, &box) == SIMPLEREGION && same(&box, 10, 10, 30, 30));
	CHECK(SelectClipRgn(dc, NULL) && GetClipBox(dc, &box) == SIMPLEREGION && same(&box, 10, 10, 60, 60));
	PatBlt(dc, 0, 0, 100, 100, WHITENESS);
	CHECK(GetPixel(dc, 9, 20) == CLR_INVALID && GetPixel(dc, 10, 10) == RGB(255, 255, 255));
	IntersectClipRect(dc, 0, 0, 30, 30);
	CHECK(SetMetaRgn(dc) == SIMPLEREGION && GetMetaRgn(dc, region) == 1);
	CHECK(GetRgnBox(region, &box) == SIMPLEREGION && same(&box, 10, 10, 30, 30));
	CHECK(RestoreDC(dc, saved) && GetMetaRgn(dc, region) == 0 && GetPixel(dc, 9, 20) == 0);
	DeleteObject(region);
	DeleteObject(clip);
	return 0;
}

static int drawn_rectangle(HDC dc)
{
	RECT box = {1, 1, 1, 1};
	CHECK(GetBoundsRect(dc, &box, 0) == DCB_RESET && same(&box, 0, 0, 0, 0));
	CHECK(SetBoundsRect(dc, NULL, DCB_ENABLE | DCB_RESET) == (DCB_DISABLE | DCB_RESET));
	PatBlt(dc, 20, 30, 10, 5, WHITENESS);
	CHECK(GetBoundsRect(dc, &box, 0) == DCB_SET && same(&box, 20, 30, 30, 35));
	PatBlt(dc, 90, 95, 50, 50, WHITENESS);
	CHECK(GetBoundsRect(dc, &box, DCB_RESET) == DCB_SET && same(&box, 20, 30, 100, 100));
	CHECK(GetBoundsRect(dc, &box, 0) == DCB_RESET);
	SetRect(&box, 5, 6, 7, 8);
	CHECK(SetBoundsRect(dc, &box, DCB_ACCUMULATE | DCB_DISABLE) == (DCB_ENABLE | DCB_RESET));
	PatBlt(dc, 20, 30, 10, 5, WHITENESS);
	CHECK(GetBoundsRect(dc, &box, 0) == DCB_SET && same(&box, 5, 6, 7, 8));
	CHECK(SetBoundsRect(dc, NULL, DCB_RESET) == (DCB_DISABLE | DCB_SET));
	return 0;
}

static int adjustments(HDC dc)
{
	COLORADJUSTMENT colours = {0};
	SIZE size;
	CHECK(GetColorAdjustment(dc, &colours) && colours.caSize == sizeof colours && colours.caRedGamma == 10000);
	CHECK(colours.caReferenceWhite == 10000 && !colours.caReferenceBlack && !colours.caContrast && !colours.caFlags);
	colours.caContrast = -20;
	CHECK(SetColorAdjustment(dc, &colours));
	colours.caSize = 3;
	CHECK(!SetColorAdjustment(dc, &colours));
	colours.caContrast = 0;
	CHECK(GetColorAdjustment(dc, &colours) && colours.caContrast == -20);
	/* A device of 1000 pixels and 100 millimetres has a tenth of a millimetre for each pixel. */
	/* The toolchain has no import of this function. */
	BOOL (WINAPI *const resolution)(HDC, DWORD, DWORD, DWORD, DWORD) = (void *)GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "SetVirtualResolution");
	const int saved = SaveDC(dc);
	CHECK(resolution && !resolution(dc, 1000, 0, 100, 100) && resolution(dc, 1000, 1000, 100, 100));
	CHECK(SetMapMode(dc, MM_LOMETRIC) == MM_TEXT);
	CHECK(GetViewportExtEx(dc, &size) && size.cx == 1000 && size.cy == -1000);
	CHECK(GetWindowExtEx(dc, &size) && size.cx == 1000 && size.cy == 1000);
	CHECK(resolution(dc, 0, 0, 0, 0) && RestoreDC(dc, saved));
	return 0;
}

static int kerning(HDC dc)
{
	static KERNINGPAIR pairs[4096];
	const HFONT font = CreateFontW(-100, 0, 0, 0, 400, FALSE, FALSE, FALSE, ANSI_CHARSET, 0, 0, 0, 0, L"Arial");
	const HGDIOBJ before = SelectObject(dc, font);
	const DWORD count = GetKerningPairsW(dc, 0, NULL);
	int found = 0;
	CHECK(count > 100 && GetKerningPairsW(dc, 10, pairs) == 10);
	const DWORD copied = GetKerningPairsW(dc, 4096, pairs);
	CHECK(copied == (count < 4096 ? count : 4096));
	for (DWORD index = 0; index < copied; ++index)
		if (pairs[index].wFirst == 'A' && pairs[index].wSecond == 'V')
			found = pairs[index].iKernAmount;
	/* 152 of the 2048 units of the em. */
	CHECK(found == -7);
	CHECK(GetKerningPairsA(dc, 0, NULL) > 100 && GetKerningPairsA(dc, 0, NULL) <= count);
	SelectObject(dc, before);
	DeleteObject(font);
	return 0;
}

static int glyph_runs(HDC dc)
{
	static const WCHAR text[] = L"ab cd ef";
	enum { COUNT = 8 };
	SCRIPT_CACHE cache = NULL;
	SCRIPT_ITEM items[COUNT + 1];
	WORD glyphs[COUNT * 2], shaped[COUNT * 2], clusters[COUNT];
	SCRIPT_CHARPROP characters[COUNT];
	SCRIPT_GLYPHPROP properties[COUNT * 2];
	SCRIPT_VISATTR attributes[COUNT * 2];
	SCRIPT_STRING_ANALYSIS analysis = NULL;
	GOFFSET offsets[COUNT * 2];
	ABC abc, glyph;
	int advances[COUNT * 2], justified[COUNT * 2], widths[COUNT], count = 0, total = 0, sum = 0;
	long height = 0;
	UINT order[COUNT];
	TEXTMETRICW metrics;
	const HFONT font = CreateFontW(-20, 0, 0, 0, 400, FALSE, FALSE, FALSE, ANSI_CHARSET, 0, 0, 0, 0, L"Arial");
	const HGDIOBJ before = SelectObject(dc, font);
	CHECK(ScriptItemize(text, COUNT, COUNT, NULL, NULL, items, &count) == S_OK && count == 1);
	CHECK(ScriptGetCMap(dc, &cache, text, COUNT, 0, glyphs) == S_OK && glyphs[0] && glyphs[0] != glyphs[1]);
	CHECK(GetTextMetricsW(dc, &metrics) && ScriptCacheGetHeight(dc, &cache, &height) == S_OK && height == metrics.tmHeight);
	CHECK(ScriptShapeOpenType(dc, &cache, &items[0].a, 0x6e74616c, 0, NULL, NULL, 0, text, COUNT, COUNT * 2, clusters, characters, shaped, properties,
		&count) == S_OK && count == COUNT);
	for (int index = 0; index < COUNT; ++index)
		CHECK(shaped[index] == glyphs[index] && clusters[index] == index && properties[index].sva.fClusterStart && characters[index].fCanGlyphAlone == (text[index] == L' '));
	CHECK(ScriptPlaceOpenType(dc, &cache, &items[0].a, 0x6e74616c, 0, NULL, NULL, 0, text, clusters, characters, COUNT, shaped, properties, count,
		advances, offsets, &abc) == S_OK);
	for (int index = 0; index < COUNT; ++index)
		total += advances[index], attributes[index] = properties[index].sva;
	CHECK(total > 0 && abc.abcA + (int)abc.abcB + abc.abcC == total);
	CHECK(ScriptGetGlyphABCWidth(dc, &cache, shaped[0], &glyph) == S_OK && glyph.abcA + (int)glyph.abcB + glyph.abcC == advances[0]);
	/* The two blanks share what a justified line is longer. */
	CHECK(ScriptJustify(attributes, advances, COUNT, 11, 0, justified) == S_OK);
	CHECK(justified[2] == advances[2] + 5 && justified[5] == advances[5] + 6 && justified[0] == advances[0]);
	for (int index = 0; index < COUNT; ++index)
		widths[index] = advances[index] + index, sum += index;
	CHECK(ScriptApplyLogicalWidth(widths, COUNT, COUNT, clusters, attributes, advances, &items[0].a, &abc, justified) == S_OK);
	CHECK(justified[7] == advances[7] + 7 && abc.abcA + (int)abc.abcB + abc.abcC == total + sum);
	CHECK(ScriptFreeCache(&cache) == S_OK);

	CHECK(ScriptStringAnalyse(dc, text, COUNT, COUNT * 2 + 16, -1, SSA_GLYPHS | SSA_BREAK, 0, NULL, NULL, NULL, NULL, NULL, &analysis) == S_OK);
	const SCRIPT_LOGATTR *breaks = ScriptString_pLogAttr(analysis);
	CHECK(breaks && breaks[2].fWhiteSpace && !breaks[1].fWhiteSpace && !breaks[0].fSoftBreak && breaks[3].fSoftBreak && breaks[3].fWordStop);
	CHECK(ScriptStringGetOrder(analysis, order) == S_OK && order[0] == 0 && order[7] == 7);
	CHECK(ScriptStringValidate(analysis) == S_OK && ScriptStringFree(&analysis) == S_OK);
	SelectObject(dc, before);
	DeleteObject(font);
	return 0;
}

static int extended_font(void)
{
	ENUMLOGFONTEXDVW wide = {0};
	LOGFONTW logical;
	wide.elfEnumLogfontEx.elfLogFont.lfHeight = -33;
	lstrcpyW(wide.elfEnumLogfontEx.elfLogFont.lfFaceName, L"Arial");
	wide.elfDesignVector.dvReserved = STAMP_DESIGNVECTOR;
	const HFONT font = CreateFontIndirectExW(&wide);
	CHECK(font && GetObjectW(font, sizeof logical, &logical) == sizeof logical);
	CHECK(logical.lfHeight == -33 && !lstrcmpW(logical.lfFaceName, L"Arial") && DeleteObject(font));
	return 0;
}

int raven_entry(void)
{
	BITMAPINFO info = {.bmiHeader = {sizeof info.bmiHeader, 100, -100, 1, 32, BI_RGB}};
	void *pixels;
	const HDC dc = CreateCompatibleDC(NULL);
	const HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
	const HGDIOBJ kept = SelectObject(dc, bitmap);
	int line = meta_region(dc);
	if (!line) line = drawn_rectangle(dc);
	if (!line) line = adjustments(dc);
	if (!line) line = kerning(dc);
	if (!line) line = extended_font();
	if (!line) line = glyph_runs(dc);
	SelectObject(dc, kept);
	DeleteObject(bitmap);
	DeleteDC(dc);
	return line;
}
