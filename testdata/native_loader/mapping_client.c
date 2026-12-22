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
