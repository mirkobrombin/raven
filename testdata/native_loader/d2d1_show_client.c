// A Direct2D target bound to a device context leaves its frame there: at the place it was bound to, inside the clip region, with the
// alpha a DIB section of 32 bits keeps, and in the colors of a bitmap of another depth. A second frame replaces the first. The exit code
// names the first check that failed.
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <d2d1.h>

enum { WIDE = 64, HIGH = 48, LEFT = 10, TOP = 6, RIGHT = 50, BOTTOM = 40 };

typedef HRESULT (WINAPI *create_function)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS *, void **);

static HDC section(int depth, void **bits)
{
	static BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), WIDE, -HIGH, 1, 32, BI_RGB}};
	HDC dc = CreateCompatibleDC(NULL);
	HBITMAP bitmap;
	info.bmiHeader.biBitCount = (WORD)depth;
	bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, bits, NULL, 0);
	if (!bitmap || !SelectObject(dc, bitmap))
		return NULL;
	return dc;
}

static BOOL frame(ID2D1DCRenderTarget *target, HDC dc, const D2D1_COLOR_F *color)
{
	const RECT place = {LEFT, TOP, RIGHT, BOTTOM};
	if (FAILED(ID2D1DCRenderTarget_BindDC(target, dc, &place)))
		return FALSE;
	ID2D1DCRenderTarget_BeginDraw(target);
	ID2D1DCRenderTarget_Clear(target, color);
	return SUCCEEDED(ID2D1DCRenderTarget_EndDraw(target, NULL, NULL));
}

static BOOL near_to(COLORREF have, int red, int green, int blue)
{
	const int r = GetRValue(have) - red, g = GetGValue(have) - green, b = GetBValue(have) - blue;
	return r >= -8 && r <= 8 && g >= -8 && g <= 8 && b >= -8 && b <= 8;
}

int raven_entry(void)
{
	const D2D1_COLOR_F orange = {1.0f, 0.5f, 0.0f, 1.0f}, blue = {0.0f, 0.0f, 1.0f, 1.0f};
	const D2D1_RENDER_TARGET_PROPERTIES properties = {D2D1_RENDER_TARGET_TYPE_DEFAULT, {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}};
	static const int depths[] = {32, 24, 16};
	HMODULE library = LoadLibraryW(L"d2d1.dll");
	create_function create = library ? (create_function)GetProcAddress(library, "D2D1CreateFactory") : NULL;
	ID2D1Factory *factory = NULL;
	ID2D1DCRenderTarget *target = NULL;
	int index;
	if (!create || FAILED(create(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory, NULL, (void **)&factory)))
		return 1;
	if (FAILED(ID2D1Factory_CreateDCRenderTarget(factory, &properties, &target)))
		return 2;
	for (index = 0; index < 3; ++index) {
		void *bits = NULL;
		HDC dc = section(depths[index], &bits);
		const int base = 10 * (index + 1);
		if (!dc)
			return base;
		if (!frame(target, dc, &orange))
			return base + 1;
		if (!near_to(GetPixel(dc, LEFT, TOP), 255, 128, 0) || !near_to(GetPixel(dc, RIGHT - 1, BOTTOM - 1), 255, 128, 0))
			return base + 2;
		if (GetPixel(dc, LEFT - 1, TOP) || GetPixel(dc, LEFT, TOP - 1) || GetPixel(dc, RIGHT, BOTTOM - 1) || GetPixel(dc, RIGHT - 1, BOTTOM))
			return base + 3;
		if (depths[index] == 32 && ((const DWORD *)bits)[TOP * WIDE + LEFT] >> 24 != 255)
			return base + 4;
		SelectClipRgn(dc, CreateRectRgn(20, 10, 30, 20));
		if (!frame(target, dc, &blue))
			return base + 5;
		SelectClipRgn(dc, NULL);
		if (!near_to(GetPixel(dc, 20, 10), 0, 0, 255) || !near_to(GetPixel(dc, 29, 19), 0, 0, 255))
			return base + 6;
		if (!near_to(GetPixel(dc, 19, 10), 255, 128, 0) || !near_to(GetPixel(dc, 30, 19), 255, 128, 0))
			return base + 7;
		DeleteDC(dc);
	}
	ID2D1DCRenderTarget_Release(target);
	ID2D1Factory_Release(factory);
	return 0;
}
