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
