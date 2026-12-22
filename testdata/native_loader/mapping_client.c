/* Drawing through mapping modes, extents and world transforms into a memory context, read back pixel by pixel after the mapping is put
   back, with the measures text gives in logical units. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

enum { SIDE = 200 };
static const COLORREF white = RGB(255, 255, 255), black = RGB(0, 0, 0), red = RGB(255, 0, 0), green = RGB(0, 255, 0);

static void clear(HDC dc)
{
	PatBlt(dc, 0, 0, SIDE, SIDE, WHITENESS);
}

/* One logical unit is `x` by `y` pixels. */
static BOOL scale(HDC dc, int x, int y)
{
	return SetMapMode(dc, MM_ANISOTROPIC) && SetWindowExtEx(dc, 1, 1, NULL) && SetViewportExtEx(dc, x, y, NULL);
}

static void plain(HDC dc)
{
	SetWindowOrgEx(dc, 0, 0, NULL);
	SetViewportOrgEx(dc, 0, 0, NULL);
	SetMapMode(dc, MM_TEXT);
}

static BOOL near_to(LONG value, LONG wanted, LONG room)
{
	return value >= wanted - room && value <= wanted + room;
}

static int check_modes(HDC dc)
{
	SIZE size;
	POINT points[2] = {{10, 20}, {-3, 4}};
	const int pixels = GetDeviceCaps(dc, HORZRES), millimetres = GetDeviceCaps(dc, HORZSIZE);
	if (GetMapMode(dc) != MM_TEXT || !SetWindowExtEx(dc, 7, 7, &size) || size.cx != 1 || !GetWindowExtEx(dc, &size) || size.cx != 1)
		return 10;
	if (SetMapMode(dc, 9) || SetMapMode(dc, MM_ANISOTROPIC) != MM_TEXT || GetMapMode(dc) != MM_ANISOTROPIC)
		return 11;
	if (!SetWindowExtEx(dc, 2, 4, &size) || size.cx != 1 || size.cy != 1 || !SetViewportExtEx(dc, 6, -8, NULL) || SetWindowExtEx(dc, 0, 1, NULL))
		return 12;
	if (!SetViewportOrgEx(dc, 100, 50, NULL) || !SetWindowOrgEx(dc, 1, 2, NULL) || !LPtoDP(dc, points, 2) || points[0].x != 127 || points[0].y != 14 ||
		points[1].x != 88 || points[1].y != 46)
		return 13;
	if (!DPtoLP(dc, points, 2) || points[0].x != 10 || points[0].y != 20 || points[1].x != -3 || points[1].y != 4)
		return 14;
	if (!ScaleViewportExtEx(dc, 1, 2, 3, 1, &size) || size.cx != 6 || size.cy != -8 || !GetViewportExtEx(dc, &size) || size.cx != 3 || size.cy != -24)
		return 15;
	/* A saved context gets its whole mapping back. */
	if (!SaveDC(dc))
		return 16;
	plain(dc);
	if (!RestoreDC(dc, -1) || GetMapMode(dc) != MM_ANISOTROPIC || !GetViewportExtEx(dc, &size) || size.cx != 3 || size.cy != -24)
		return 17;
	plain(dc);
	/* A tenth of a millimetre per unit, with y upwards. */
	points[0].x = millimetres * 10;
	points[0].y = 100;
	if (SetMapMode(dc, MM_LOMETRIC) != MM_TEXT || !LPtoDP(dc, points, 1) || !near_to(points[0].x, pixels, 1) || points[0].y >= 0)
		return 18;
	if (!SetMapMode(dc, MM_ISOTROPIC) || !SetWindowExtEx(dc, 100, 100, NULL) || !SetViewportExtEx(dc, 100, 50, NULL) || !GetViewportExtEx(dc, &size) ||
		!near_to(size.cx, 50, 2) || !near_to(size.cy, 50, 2))
		return 19;
	plain(dc);
	return 0;
}

static int check_shapes(HDC dc)
{
	RECT rect = {10, 10, 20, 15}, box;
	POINT point;
	const HPEN pen = CreatePen(PS_SOLID, 2, black);
	const HGDIOBJ old = SelectObject(dc, pen);
	clear(dc);
	scale(dc, 4, 2);
	if (!Rectangle(dc, 10, 10, 20, 20))
		return 30;
	/* The pen is two logical units wide, eight pixels. */
	plain(dc);
	if (GetPixel(dc, 60, 30) != red || GetPixel(dc, 41, 30) != black || GetPixel(dc, 60, 45) != red || GetPixel(dc, 90, 30) != white)
		return 31;
	SelectObject(dc, old);
	DeleteObject(pen);

	clear(dc);
	scale(dc, 4, 2);
	if (!MoveToEx(dc, 5, 5, NULL) || !LineTo(dc, 25, 5) || !GetCurrentPositionEx(dc, &point) || point.x != 25 || point.y != 5)
		return 32;
	plain(dc);
	if (GetPixel(dc, 21, 10) != black || GetPixel(dc, 98, 10) != black || GetPixel(dc, 102, 10) != white || !GetCurrentPositionEx(dc, &point) || point.x != 25)
		return 33;

	clear(dc);
	scale(dc, 4, 2);
	FillRect(dc, &rect, (HBRUSH)GetStockObject(BLACK_BRUSH));
	if (SetPixel(dc, 1, 1, red) != red || GetPixel(dc, 1, 1) != red)
		return 34;
	plain(dc);
	if (GetPixel(dc, 40, 20) != black || GetPixel(dc, 79, 29) != black || GetPixel(dc, 80, 29) != white || GetPixel(dc, 39, 20) != white || GetPixel(dc, 4, 2) != red)
		return 35;

	/* Clipping is set in logical units and stays on its pixels. */
	clear(dc);
	scale(dc, 4, 2);
	if (!IntersectClipRect(dc, 5, 5, 15, 15) || !GetClipBox(dc, &box) || box.left != 5 || box.top != 5 || box.right != 15 || box.bottom != 15)
		return 36;
	plain(dc);
	if (!GetClipBox(dc, &box) || box.left != 20 || box.top != 10 || box.right != 60 || box.bottom != 30)
		return 37;
	SetViewportOrgEx(dc, 10, 5, NULL);
	if (!GetClipBox(dc, &box) || box.left != 10 || box.top != 5 || !IntersectClipRect(dc, 20, 0, 90, 90))
		return 38;
	SetViewportOrgEx(dc, 0, 0, NULL);
	if (!GetClipBox(dc, &box) || box.left != 30 || box.top != 10 || box.right != 60)
		return 39;
	SelectClipRgn(dc, NULL);
	return 0;
}

static int check_images(HDC dc)
{
	const HDC memory = CreateCompatibleDC(dc);
	const HBITMAP bitmap = CreateCompatibleBitmap(dc, 4, 4);
	const HGDIOBJ old = SelectObject(memory, bitmap);
	const RECT top = {0, 0, 4, 2}, bottom = {0, 2, 4, 4};
	const HBRUSH ink = CreateSolidBrush(green);
	static const DWORD lines[4] = {0x000000ff, 0x000000ff, 0x00ff0000, 0x00ff0000};
	BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), 1, -4, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {{0, 0, 0, 0}}};
	FillRect(memory, &top, (HBRUSH)GetStockObject(BLACK_BRUSH));
	FillRect(memory, &bottom, ink);
	DeleteObject(ink);
	clear(dc);
	scale(dc, 5, 10);
	if (!BitBlt(dc, 1, 1, 4, 4, memory, 0, 0, SRCCOPY))
		return 50;
	if (StretchDIBits(dc, 10, 1, 2, 4, 0, 0, 1, 4, lines, &info, DIB_RGB_COLORS, SRCCOPY) <= 0 || !PatBlt(dc, 20, 1, 2, 2, BLACKNESS))
		return 51;
	plain(dc);
	if (GetPixel(dc, 5, 10) != black || GetPixel(dc, 24, 29) != black || GetPixel(dc, 24, 30) != green || GetPixel(dc, 5, 49) != green || GetPixel(dc, 25, 20) != white)
		return 52;
	if (GetPixel(dc, 50, 10) != RGB(0, 0, 255) || GetPixel(dc, 59, 49) != red || GetPixel(dc, 60, 49) != white)
		return 53;
	if (GetPixel(dc, 100, 10) != black || GetPixel(dc, 109, 29) != black || GetPixel(dc, 110, 29) != white)
		return 54;
	/* With y upwards an image drawn to a negative height stands upright. */
	clear(dc);
	scale(dc, 1, -1);
	SetViewportOrgEx(dc, 0, 100, NULL);
	if (!StretchBlt(dc, 10, 50, 40, -40, memory, 0, 0, 4, 4, SRCCOPY))
		return 55;
	plain(dc);
	if (GetPixel(dc, 20, 55) != black || GetPixel(dc, 20, 85) != green)
		return 56;
	SelectObject(memory, old);
	DeleteObject(bitmap);
	DeleteDC(memory);
	return 0;
}
