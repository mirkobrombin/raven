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
	if (GetPixel(dc, 60, 30) != red || GetPixel(dc, 41, 30) != black || GetPixel(dc, 60, 39) != black || GetPixel(dc, 60, 50) != white || GetPixel(dc, 90, 30) != white)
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

static int check_world(HDC dc)
{
	/* A quarter turn clockwise on the screen about (100, 100): right becomes down, down becomes left. */
	const XFORM turn = {0, 1, -1, 0, 100, 100}, twice = {2, 0, 0, 2, 0, 0};
	const RECT rect = {10, 10, 50, 20};
	XFORM got;
	POINT point = {10, 20};
	const HDC memory = CreateCompatibleDC(dc);
	const HBITMAP bitmap = CreateCompatibleBitmap(dc, 4, 4);
	const HGDIOBJ old = SelectObject(memory, bitmap);
	const RECT left = {0, 0, 2, 4}, right = {2, 0, 4, 4};
	const HBRUSH ink = CreateSolidBrush(green);
	FillRect(memory, &left, (HBRUSH)GetStockObject(BLACK_BRUSH));
	FillRect(memory, &right, ink);
	DeleteObject(ink);
	if (SetWorldTransform(dc, &turn) || !SetGraphicsMode(dc, GM_ADVANCED) || !SetWorldTransform(dc, &turn))
		return 70;
	if (!LPtoDP(dc, &point, 1) || point.x != 80 || point.y != 110 || !DPtoLP(dc, &point, 1) || point.x != 10 || point.y != 20)
		return 71;
	clear(dc);
	clear(dc);
	if (!FillRect(dc, &rect, (HBRUSH)GetStockObject(BLACK_BRUSH)) || !StretchBlt(dc, 60, 10, 20, 20, memory, 0, 0, 4, 4, SRCCOPY))
		return 72;
	if (!Ellipse(dc, 10, 40, 50, 60))
		return 73;
	if (!ModifyWorldTransform(dc, NULL, MWT_IDENTITY))
		return 74;
	/* The rectangle covers x 80 to 90 and y 110 to 150, the image x 70 to 90 and y 160 to 180 with its left half above. */
	if (GetPixel(dc, 85, 112) != black || GetPixel(dc, 81, 148) != black || GetPixel(dc, 92, 130) == black || GetPixel(dc, 85, 152) == black)
		return 75;
	if (GetPixel(dc, 80, 164) != black || GetPixel(dc, 80, 175) != green)
		return 76;
	if (GetPixel(dc, 50, 130) != red || GetPixel(dc, 50, 115) != red || GetPixel(dc, 42, 112) == red)
		return 77;
	if (!SetWorldTransform(dc, &twice) || !ModifyWorldTransform(dc, &turn, MWT_RIGHTMULTIPLY) || !GetWorldTransform(dc, &got) || got.eM12 != 2 || got.eDx != 100)
		return 78;
	if (!ModifyWorldTransform(dc, NULL, MWT_IDENTITY) || !SetGraphicsMode(dc, GM_COMPATIBLE))
		return 79;
	SelectObject(memory, old);
	DeleteObject(bitmap);
	DeleteDC(memory);
	return 0;
}

static int count_ink(HDC dc, int left, int top, int right, int bottom)
{
	int count = 0;
	for (int y = top; y < bottom; ++y)
		for (int x = left; x < right; ++x)
			count += GetPixel(dc, x, y) != white;
	return count;
}

static int check_text(HDC dc)
{
	static const WCHAR text[] = L"HHHH";
	const HFONT font = CreateFontW(-20, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Arial");
	const HGDIOBJ old = SelectObject(dc, font);
	const XFORM turn = {0, 1, -1, 0, 100, 10};
	SIZE plain_size, size;
	TEXTMETRICW plain_metrics, metrics;
	if (!GetTextExtentPoint32W(dc, text, 4, &plain_size) || !GetTextMetricsW(dc, &plain_metrics))
		return 90;
	scale(dc, 2, 2);
	/* Twice as many pixels are the same logical size, but for the rounding of the hinted widths. */
	if (!GetTextExtentPoint32W(dc, text, 4, &size) || !near_to(size.cx, plain_size.cx, 3) || !near_to(size.cy, plain_size.cy, 1))
		return 91;
	if (!GetTextMetricsW(dc, &metrics) || !near_to(metrics.tmHeight, plain_metrics.tmHeight, 1) || !near_to(metrics.tmAscent, plain_metrics.tmAscent, 1))
		return 92;
	clear(dc);
	plain(dc);
	clear(dc);
	scale(dc, 2, 2);
	if (!TextOutW(dc, 5, 5, text, 4))
		return 93;
	plain(dc);
	/* The letters reach past where they would end at half the size, across and down. */
	if (!count_ink(dc, 10 + plain_size.cx + 4, 10, 10 + plain_size.cx * 2 + 4, 10 + plain_size.cy * 2) || !count_ink(dc, 10, 10 + plain_size.cy + 2, 100, 10 + plain_size.cy * 2))
		return 94;
	clear(dc);
	SetBkMode(dc, TRANSPARENT);
	if (!SetGraphicsMode(dc, GM_ADVANCED) || !SetWorldTransform(dc, &turn) || !TextOutW(dc, 0, 0, text, 4))
		return 95;
	ModifyWorldTransform(dc, NULL, MWT_IDENTITY);
	SetGraphicsMode(dc, GM_COMPATIBLE);
	/* The run goes down from (100, 10), with its cell to the left. */
	if (!count_ink(dc, 100 - plain_size.cy, 12, 100, 10 + plain_size.cx) || count_ink(dc, 104, 0, SIDE, SIDE) || !count_ink(dc, 70, 10 + plain_size.cx / 2, 100, 10 + plain_size.cx))
		return 96;
	SelectObject(dc, old);
	DeleteObject(font);
	return 0;
}

static int check_gradient(HDC dc)
{
	TRIVERTEX vertices[3] = {{0, 0, 0xff00, 0, 0, 0}, {100, 0, 0xff00, 0, 0, 0}, {0, 100, 0, 0, 0xff00, 0}};
	GRADIENT_TRIANGLE triangle = {0, 1, 2};
	COLORREF color;
	clear(dc);
	if (!GradientFill(dc, vertices, 3, &triangle, 1, GRADIENT_FILL_TRIANGLE))
		return 110;
	color = GetPixel(dc, 10, 50);
	if (!near_to(GetRValue(color), 127, 6) || !near_to(GetBValue(color), 127, 6) || GetGValue(color) || GetPixel(dc, 80, 80) != white || GetRValue(GetPixel(dc, 50, 1)) < 245)
		return 111;
	return 0;
}

int raven_entry(void)
{
	static BITMAPINFO info;
	void *bits = NULL;
	int failed;
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = SIDE;
	info.bmiHeader.biHeight = -SIDE;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	const HDC dc = CreateCompatibleDC(NULL);
	const HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	const HBRUSH brush = CreateSolidBrush(red);
	if (!dc || !bitmap || !brush || !SelectObject(dc, bitmap) || !SelectObject(dc, brush))
		return 1;
	if ((failed = check_modes(dc)) || (failed = check_shapes(dc)) || (failed = check_images(dc)) || (failed = check_world(dc)) || (failed = check_text(dc)) ||
		(failed = check_gradient(dc)))
		return failed;
	return 0;
}
