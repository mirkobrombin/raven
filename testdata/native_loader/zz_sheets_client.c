#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include "../../native/guest/raven-d3dx11/drawing.h"
#include "made_font.h"
#include "measured_lines.h"
#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)
static ID3D10Device *device;
static made_font file;
static void show(const WCHAR *name, int height, UINT width, UINT quality, UINT weight, BOOL pixels)
{
	static const MAT2 same = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
	ID3DX10Font *font = NULL;
	TEXTMETRICW m;
	RECT box;
	POINT place;
	if (FAILED(D3DX10CreateFontW(device, height, width, weight, 1, FALSE, name[0] == 'W' || name[0] == 'S' && name[1] == 'y' ? SYMBOL_CHARSET : DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, quality, DEFAULT_PITCH, name, &font)))
		return;
	const HDC dc = CALL(font, GetDC);
	CALL(font, GetTextMetricsW, &m);
	note("%c%c%c%d w%d q%d b%d:", name[0], name[1], name[2], height, width, quality, weight);
	note(" h %d asc %d ave %d max %d over %d ext %d\n", m.tmHeight, m.tmAscent, m.tmAveCharWidth, m.tmMaxCharWidth, m.tmOverhang, m.tmExternalLeading);
	for (UINT glyph = 0; glyph < (pixels ? 7 : 40); glyph += pixels ? 1 : 3) {
		ID3D10ShaderResourceView *view = NULL;
		D3D10_TEXTURE2D_DESC desc = {0};
		ID3D10Texture2D *texture = NULL;
		if (FAILED(CALL(font, GetGlyphData, glyph, &view, &box, &place)))
			continue;
		if (view) {
			CALL(view, GetResource, (ID3D10Resource **)&texture);
			CALL(texture, GetDesc, &desc);
		}
		GLYPHMETRICS g = {0}, b = {0};
		ABC abc = {0};
		int wide = 0;
		GetGlyphOutlineW(dc, glyph, GGO_GRAY8_BITMAP | GGO_GLYPH_INDEX, &g, 0, NULL, &same);
		GetGlyphOutlineW(dc, glyph, GGO_BITMAP | GGO_GLYPH_INDEX, &b, 0, NULL, &same);
		GetCharABCWidthsI(dc, glyph, 1, NULL, &abc);
		GetCharWidthI(dc, glyph, 1, NULL, &wide);
		note(" g%d %d [%d,%d,%d,%d", glyph, desc.Width, box.left, box.top, box.right, box.bottom);
		note(" %d,%d] gray %dx%d", place.x, place.y, g.gmBlackBoxX, g.gmBlackBoxY);
		note(" %d,%d adv %d", g.gmptGlyphOrigin.x, g.gmptGlyphOrigin.y, g.gmCellIncX);
		note(" mono %dx%d %d,%d", b.gmBlackBoxX, b.gmBlackBoxY, b.gmptGlyphOrigin.x, b.gmptGlyphOrigin.y);
		note(" abc %d %d %d wide %d\n", abc.abcA, abc.abcB, abc.abcC, wide);
		if (pixels && texture) {
			ID3D10Texture2D *copy = NULL;
			D3D10_MAPPED_TEXTURE2D mapped;
			desc.Usage = D3D10_USAGE_STAGING; desc.BindFlags = 0; desc.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
			CALL(device, CreateTexture2D, &desc, NULL, &copy);
			CALL(device, CopyResource, (ID3D10Resource *)copy, (ID3D10Resource *)texture);
			if (SUCCEEDED(CALL(copy, Map, 0, D3D10_MAP_READ, 0, &mapped))) {
				for (int y = box.top - 1; y <= box.top + 3; ++y) {
					if (y < 0) continue;
					note("   y%d:", y);
					for (int x = box.left - 1; x <= box.right; ++x)
						if (x >= 0)
							note(" %x", ((DWORD *)((BYTE *)mapped.pData + y * mapped.RowPitch))[x]);
					note("\n");
				}
				CALL(copy, Unmap, 0);
			}
			CALL(copy, Release);
		}
		if (texture) CALL(texture, Release);
		if (view) CALL(view, Release);
	}
	CALL(font, Release);
}
__declspec(dllexport) void raven_entry(void)
{
	DWORD count;
	HRESULT (WINAPI *const create)(IDXGIAdapter *, D3D10_DRIVER_TYPE, HMODULE, UINT, D3D10_FEATURE_LEVEL1, UINT, ID3D10Device1 **) =
		(void *)GetProcAddress(LoadLibraryA("d3d10_1.dll"), "D3D10CreateDevice1");
	create(NULL, D3D10_DRIVER_TYPE_WARP, NULL, 0, D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, (ID3D10Device1 **)&device);
	make_font(&file, L"RavenHelper", 0);
	AddFontMemResourceEx(file.bytes, file.size, NULL, &count);
	static const int sizes[] = {-8, -10, -20, -40, 72};
	for (int size = 0; size < ARRAYSIZE(sizes); ++size)
		for (int quality = 0; quality < 6; ++quality)
			show(L"RavenHelper", sizes[size], 0, quality, FW_NORMAL, size == 2);
	show(L"RavenHelper", -20, 0, DEFAULT_QUALITY, FW_BOLD, TRUE);
	show(L"RavenHelper", -20, 20, DEFAULT_QUALITY, FW_NORMAL, TRUE);
	static const WCHAR *const names[] = {L"Arial", L"Courier New", L"Wingdings", L"Symbol", L"Marlett", L"Segoe UI"};
	static const int heights[] = {1, 2, 3, 6, 9, 10, 12, 17, 30, 33, 72, 100, 129, 250, 258};
	for (int name = 0; name < ARRAYSIZE(names); ++name)
		for (int height = 0; height < ARRAYSIZE(heights); ++height)
			show(names[name], heights[height], 0, DEFAULT_QUALITY, FW_NORMAL, FALSE);
	show(L"Arial", 12, 40, DEFAULT_QUALITY, FW_NORMAL, FALSE);
	show(L"Arial", 40, 5, DEFAULT_QUALITY, FW_NORMAL, FALSE);
}
