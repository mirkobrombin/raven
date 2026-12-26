// Glyph indices are the selected face's own, the ones its cmap table gives, as programs that read the table themselves (Qt) compute
// them: GetGlyphIndicesW, GetCharWidthI, GetCharABCWidthsI, GetGlyphOutlineW with GGO_GLYPH_INDEX, ExtTextOutW with ETO_GLYPH_INDEX and
// Uniscribe's shape, place, font properties and text calls all agree with it. GetGlyphOutlineW measures a glyph of a very large font,
// as programs create one to read design metrics, and gives outlines and turned glyphs.
#include <windows.h>
#include <usp10.h>

#define CMAP_TAG 0x70616d63 /* 'cmap' in the byte order GetFontData takes */

static unsigned char cmap[65536];
static DWORD *pixels;

static unsigned big16(const unsigned char *at) { return (unsigned)at[0] << 8 | at[1]; }
static unsigned big32(const unsigned char *at) { return big16(at) << 16 | big16(at + 2); }

// The glyph of a BMP character from the Windows Unicode subtable (platform 3, encoding 1, format 4), read as the TrueType specification
// lays it out; 0 when the table has no such subtable or the character is not mapped.
static unsigned cmap_glyph(DWORD size, unsigned character)
{
	if (size < 4)
		return 0;
	const unsigned tables = big16(cmap + 2);
	for (unsigned i = 0; i < tables && 4 + i * 8 + 8 <= size; i++) {
		const unsigned char *record = cmap + 4 + i * 8;
		const DWORD offset = big32(record + 4);
		if (big16(record) != 3 || big16(record + 2) != 1 || offset + 14 > size || big16(cmap + offset) != 4)
			continue;
		const unsigned char *table = cmap + offset;
		const unsigned segments = big16(table + 6) / 2;
		const unsigned char *ends = table + 14, *starts = ends + segments * 2 + 2, *deltas = starts + segments * 2, *ranges = deltas + segments * 2;
		if ((DWORD)(ranges + segments * 2 - cmap) > size)
			return 0;
		for (unsigned s = 0; s < segments; s++) {
			const unsigned end = big16(ends + s * 2), start = big16(starts + s * 2);
			if (character > end)
				continue;
			if (character < start)
				return 0;
			const unsigned delta = big16(deltas + s * 2), range = big16(ranges + s * 2);
			if (!range)
				return (character + delta) & 0xffff;
			const unsigned char *glyph = ranges + s * 2 + range + (character - start) * 2;
			if ((DWORD)(glyph + 2 - cmap) > size)
				return 0;
			const unsigned id = big16(glyph);
			return id ? (id + delta) & 0xffff : 0;
		}
	}
	return 0;
}

static HFONT arial(int height)
{
	LOGFONTW definition = {0};
	definition.lfHeight = height;
	definition.lfWeight = FW_NORMAL;
	lstrcpyW(definition.lfFaceName, L"Arial");
	return CreateFontIndirectW(&definition);
}

// The dark pixels in the bitmap after drawing black on white.
static int ink(void)
{
	int count = 0;
	for (int i = 0; i < 64 * 32; i++)
		if ((pixels[i] & 0xff) < 0x80)
			count++;
	return count;
}

static void clear(void)
{
	for (int i = 0; i < 64 * 32; i++)
		pixels[i] = 0x00ffffff;
}

typedef struct {
	int contours, lines, curves, other;
	double left, top, right, bottom;
} walked;

static double number(FIXED value) { return value.value + value.fract / 65536.0; }

static void meet(walked *so_far, const POINTFX *point)
{
	const double x = number(point->x), y = number(point->y);
	so_far->left = min(so_far->left, x);
	so_far->right = max(so_far->right, x);
	so_far->bottom = min(so_far->bottom, y);
	so_far->top = max(so_far->top, y);
}

// Whether an outline is made as documented, and what is in it.
static BOOL walk(DWORD size, WORD curve, walked *so_far)
{
	const walked nothing = {0, 0, 0, 0, 1e9, -1e9, -1e9, 1e9};
	*so_far = nothing;
	for (DWORD at = 0; at < size; ++so_far->contours) {
		const TTPOLYGONHEADER *header = (const TTPOLYGONHEADER *)(cmap + at);
		if (size - at < sizeof *header || header->cb <= sizeof *header || header->cb > size - at || header->dwType != TT_POLYGON_TYPE)
			return FALSE;
		meet(so_far, &header->pfxStart);
		DWORD inside = at + sizeof *header;
		at += header->cb;
		while (inside < at) {
			const TTPOLYCURVE *part = (const TTPOLYCURVE *)(cmap + inside);
			inside += FIELD_OFFSET(TTPOLYCURVE, apfx) + part->cpfx * sizeof *part->apfx;
			if (!part->cpfx || inside > at)
				return FALSE;
			if (part->wType == TT_PRIM_LINE)
				++so_far->lines;
			else if (part->wType == curve)
				++so_far->curves;
			else
				++so_far->other;
			for (int index = 0; index < part->cpfx; ++index)
				meet(so_far, &part->apfx[index]);
		}
	}
	return TRUE;
}

static BOOL fits(const walked *outline, const GLYPHMETRICS *metrics)
{
	const LONG left = metrics->gmptGlyphOrigin.x, top = metrics->gmptGlyphOrigin.y;
	return outline->left >= left && outline->left < left + 1 && outline->right <= left + (LONG)metrics->gmBlackBoxX && outline->top <= top && outline->top > top - 1 &&
		outline->bottom >= top - (LONG)metrics->gmBlackBoxY;
}

// The outlines of a glyph made of lines, of one made of curves, and the first one again a quarter turned.
static int check_outlines(WORD glyph)
{
	static const MAT2 identity = {{0, 1}, {0, 0}, {0, 0}, {0, 1}}, quarter = {{0, 0}, {0, 1}, {0, -1}, {0, 0}};
	const HDC dc = CreateCompatibleDC(NULL);
	const HFONT font = CreateFontW(-40, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial");
	GLYPHMETRICS metrics, turned;
	walked straight, round;
	SelectObject(dc, font);
	DWORD size = GetGlyphOutlineW(dc, glyph, GGO_NATIVE | GGO_GLYPH_INDEX, &metrics, 0, NULL, &identity);
	if (size == GDI_ERROR || !size || size > sizeof cmap || GetGlyphOutlineW(dc, glyph, GGO_NATIVE | GGO_GLYPH_INDEX, &metrics, size - 1, cmap, &identity) != GDI_ERROR)
		return 70;
	if (GetGlyphOutlineW(dc, L'A', GGO_NATIVE, &metrics, size, cmap, &identity) != size || !walk(size, TT_PRIM_QSPLINE, &straight) || straight.contours != 2 ||
		!fits(&straight, &metrics))
		return 71;
	size = GetGlyphOutlineW(dc, L'H', GGO_NATIVE, &turned, sizeof cmap, cmap, &identity);
	if (!walk(size, TT_PRIM_QSPLINE, &straight) || straight.contours != 1 || straight.lines != 1 || straight.curves || straight.other || !fits(&straight, &turned))
		return 72;
	size = GetGlyphOutlineW(dc, L'A', GGO_NATIVE, &turned, sizeof cmap, cmap, &quarter);
	if (!walk(size, TT_PRIM_QSPLINE, &straight) || straight.contours != 2 || !fits(&straight, &turned) || turned.gmCellIncX || turned.gmCellIncY != metrics.gmCellIncX ||
		turned.gmBlackBoxX != metrics.gmBlackBoxY || turned.gmBlackBoxY != metrics.gmBlackBoxX)
		return 73;
	size = GetGlyphOutlineW(dc, L'A', GGO_GRAY8_BITMAP, &turned, sizeof cmap, cmap, &quarter);
	if (size != turned.gmBlackBoxY * ((turned.gmBlackBoxX + 3) & ~3U))
		return 74;
	size = GetGlyphOutlineW(dc, L'O', GGO_NATIVE, &metrics, sizeof cmap, cmap, &identity);
	if (!walk(size, TT_PRIM_QSPLINE, &round) || round.contours != 2 || !round.curves || round.other)
		return 75;
	size = GetGlyphOutlineW(dc, L'O', GGO_BEZIER, &metrics, sizeof cmap, cmap, &identity);
	if (!walk(size, TT_PRIM_CSPLINE, &round) || round.contours != 2 || !round.curves || round.other || !fits(&round, &metrics))
		return 76;
	if (GetGlyphOutlineW(dc, L' ', GGO_NATIVE, &metrics, 0, NULL, &identity))
		return 77;
	DeleteDC(dc);
	DeleteObject(font);
	return 0;
}

int raven_entry(void)
{
	static const MAT2 identity = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
	HDC dc = CreateCompatibleDC(NULL);
	if (!dc)
		return 1;
	BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), 64, -32, 1, 32, BI_RGB}};
	void *bits = NULL;
	HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	if (!bitmap || !bits)
		return 2;
	SelectObject(dc, bitmap);
	pixels = bits;
	HFONT font = arial(-16);
	if (!font || !SelectObject(dc, font))
		return 3;

	// The glyph the face's own table names for 'A', as Qt reads it.
	const DWORD size = GetFontData(dc, CMAP_TAG, 0, NULL, 0);
	if (size == GDI_ERROR || size > sizeof cmap || GetFontData(dc, CMAP_TAG, 0, cmap, size) != size)
		return 4;
	const WORD expected = (WORD)cmap_glyph(size, 'A'), space = (WORD)cmap_glyph(size, ' ');
	if (!expected || expected == 'A' || !space)
		return 5;

	WORD glyphs[3] = {0};
	if (GetGlyphIndicesW(dc, L"A A", 3, glyphs, 0) != 3 || glyphs[0] != expected || glyphs[1] != space || glyphs[2] != expected)
		return 10;
	// A character the face lacks is its missing glyph, or 0xffff when the caller asks for it to be marked.
	const WCHAR absent = 0xffff;
	if (GetGlyphIndicesW(dc, &absent, 1, glyphs, 0) != 1 || glyphs[0] != 0)
		return 11;
	if (GetGlyphIndicesW(dc, &absent, 1, glyphs, GGI_MARK_NONEXISTING_GLYPHS) != 1 || glyphs[0] != 0xffff)
		return 12;
	if (GetGlyphIndicesW(dc, NULL, 1, glyphs, 0) != GDI_ERROR || GetGlyphIndicesW(dc, L"A", 1, NULL, 0) != GDI_ERROR)
		return 13;
	if (GetGlyphIndicesA(dc, "A", 1, glyphs, 0) != 1 || glyphs[0] != expected)
		return 14;

	// The widths by glyph are the widths by character.
	INT by_character = 0, by_glyph = 0, by_range = 0;
	ABC abc = {0};
	WORD glyph = expected;
	if (!GetCharWidth32W(dc, 'A', 'A', &by_character) || by_character <= 0)
		return 20;
	if (!GetCharWidthI(dc, 0, 1, &glyph, &by_glyph) || by_glyph != by_character)
		return 21;
	if (!GetCharWidthI(dc, expected, 1, NULL, &by_range) || by_range != by_character)
		return 22;
	if (!GetCharABCWidthsI(dc, 0, 1, &glyph, &abc) || abc.abcA + (int)abc.abcB + abc.abcC != by_character)
		return 23;
	if (GetCharWidthI(dc, 0, 1, &glyph, NULL))
		return 24;

	// GetGlyphOutlineW names the same glyph by character or by index.
	GLYPHMETRICS character_metrics = {0}, glyph_metrics = {0};
	if (GetGlyphOutlineW(dc, 'A', GGO_METRICS, &character_metrics, 0, NULL, &identity) == GDI_ERROR)
		return 30;
	if (GetGlyphOutlineW(dc, expected, GGO_METRICS | GGO_GLYPH_INDEX, &glyph_metrics, 0, NULL, &identity) == GDI_ERROR)
		return 31;
	if (glyph_metrics.gmBlackBoxX != character_metrics.gmBlackBoxX || glyph_metrics.gmBlackBoxY != character_metrics.gmBlackBoxY ||
		glyph_metrics.gmCellIncX != character_metrics.gmCellIncX || glyph_metrics.gmCellIncX != by_character ||
		glyph_metrics.gmptGlyphOrigin.y != character_metrics.gmptGlyphOrigin.y || !glyph_metrics.gmBlackBoxX || glyph_metrics.gmBlackBoxY < 8)
		return 32;
	const DWORD needed = GetGlyphOutlineW(dc, expected, GGO_GRAY8_BITMAP | GGO_GLYPH_INDEX, &glyph_metrics, 0, NULL, &identity);
	if (needed == GDI_ERROR || needed < glyph_metrics.gmBlackBoxY * ((glyph_metrics.gmBlackBoxX + 3) & ~3U))
		return 33;
	if (GetGlyphOutlineW(dc, expected, GGO_METRICS | GGO_GLYPH_INDEX, NULL, 0, NULL, &identity) != GDI_ERROR)
		return 34;

	// ETO_GLYPH_INDEX draws the glyph the character draws.
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, RGB(0, 0, 0));
	clear();
	if (!ExtTextOutW(dc, 4, 4, 0, NULL, L"A", 1, NULL))
		return 40;
	GdiFlush();
	const int character_ink = ink();
	clear();
	if (!ExtTextOutW(dc, 4, 4, ETO_GLYPH_INDEX, NULL, (const WCHAR *)&glyph, 1, NULL))
		return 41;
	GdiFlush();
	const int glyph_ink = ink();
	if (character_ink < 10 || glyph_ink * 10 < character_ink * 9 || glyph_ink * 10 > character_ink * 11)
		return 42;

	// Uniscribe shapes to the same glyphs and places them with the same widths.
	SCRIPT_CACHE cache = NULL;
	SCRIPT_ANALYSIS analysis = {0};
	WORD shaped[4] = {0}, clusters[4] = {0};
	SCRIPT_VISATTR attributes[4];
	int count = 0, advances[4] = {0};
	GOFFSET offsets[4];
	ABC run = {0};
	if (ScriptShape(dc, &cache, L"A A", 3, 4, &analysis, shaped, clusters, attributes, &count) != S_OK || count != 3 ||
		shaped[0] != expected || shaped[1] != space || shaped[2] != expected)
		return 50;
	if (ScriptPlace(dc, &cache, shaped, count, attributes, &analysis, advances, offsets, &run) != S_OK || advances[0] != by_character ||
		advances[2] != by_character)
		return 51;
	SCRIPT_FONTPROPERTIES properties = {sizeof properties};
	if (ScriptGetFontProperties(dc, &cache, &properties) != S_OK || properties.wgBlank != space || properties.wgDefault != 0)
		return 52;
	clear();
	if (ScriptTextOut(dc, &cache, 4, 4, 0, NULL, &analysis, NULL, 0, shaped, 1, advances, NULL, offsets) != S_OK)
		return 53;
	GdiFlush();
	const int script_ink = ink();
	if (script_ink * 10 < character_ink * 9 || script_ink * 10 > character_ink * 11)
		return 54;

	// A surrogate pair is one glyph, which both of its units' clusters name, and positions go through the clusters.
	WORD pair_shaped[4] = {0}, pair_clusters[4] = {0};
	int pair_count = 0, pair_advances[4] = {0}, x = 0, position = 0, trailing = 0;
	if (ScriptShape(dc, &cache, L"A\xd83d\xde00" L"A", 4, 4, &analysis, pair_shaped, pair_clusters, attributes, &pair_count) != S_OK ||
		pair_count != 3 || pair_shaped[0] != expected || pair_shaped[2] != expected || pair_clusters[0] != 0 || pair_clusters[1] != 1 ||
		pair_clusters[2] != 1 || pair_clusters[3] != 2)
		return 55;
	if (ScriptPlace(dc, &cache, pair_shaped, pair_count, attributes, &analysis, pair_advances, offsets, &run) != S_OK || pair_advances[1] <= 0)
		return 56;
	if (ScriptCPtoX(3, FALSE, 4, pair_count, pair_clusters, attributes, pair_advances, &analysis, &x) != S_OK ||
		x != pair_advances[0] + pair_advances[1])
		return 57;
	if (ScriptXtoCP(pair_advances[0] + 1, 4, pair_count, pair_clusters, attributes, pair_advances, &analysis, &position, &trailing) != S_OK ||
		position != 1 || trailing != 0)
		return 58;

	// A character the face lacks is drawn as text output draws it, through the fallback faces, not as the face's missing glyph.
	if (!cmap_glyph(size, 0x2603)) {
		WORD lacking = 0, lacking_cluster = 0;
		int lacking_count = 0, lacking_advance = 0;
		clear();
		ExtTextOutW(dc, 4, 4, 0, NULL, L"\x2603", 1, NULL);
		GdiFlush();
		const int text_ink = ink();
		if (ScriptShape(dc, &cache, L"\x2603", 1, 1, &analysis, &lacking, &lacking_cluster, attributes, &lacking_count) != S_OK ||
			lacking_count != 1 || !lacking)
			return 59;
		if (ScriptPlace(dc, &cache, &lacking, 1, attributes, &analysis, &lacking_advance, offsets, &run) != S_OK)
			return 64;
		clear();
		if (ScriptTextOut(dc, &cache, 4, 4, 0, NULL, &analysis, NULL, 0, &lacking, 1, &lacking_advance, NULL, offsets) != S_OK)
			return 65;
		GdiFlush();
		if (ink() != text_ink)
			return 66;
	}
	ScriptFreeCache(&cache);

	// A font as large as the em square some programs create to read design metrics measures from the outline.
	HFONT large = arial(-65535);
	if (!large || !SelectObject(dc, large))
		return 60;
	GLYPHMETRICS large_metrics = {0};
	if (GetGlyphOutlineW(dc, expected, GGO_METRICS | GGO_GLYPH_INDEX, &large_metrics, 0, NULL, &identity) == GDI_ERROR)
		return 61;
	if (large_metrics.gmBlackBoxX < 20000 || large_metrics.gmBlackBoxY < 20000)
		return 62;
	INT large_width = 0;
	if (!GetCharWidthI(dc, 0, 1, &glyph, &large_width) || large_width < 20000)
		return 63;
	const int outlines = check_outlines(expected);
	if (outlines)
		return outlines;

	SelectObject(dc, GetStockObject(SYSTEM_FONT));
	DeleteObject(large);
	DeleteObject(font);
	DeleteObject(bitmap);
	DeleteDC(dc);
	return 0;
}
