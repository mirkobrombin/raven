/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* wing32.dll: WinG, with which programs of Windows 3.1 and 95 drew pictures of their own fast. A WinG bitmap is what became a DIB section. */
#include <windows.h>

#define EXPORT __declspec(dllexport)
/* The sixty-four grays or colours a halftone brush mixes. */
#define PATTERN 8

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }

EXPORT HDC WINAPI WinGCreateDC(void) { return CreateCompatibleDC(NULL); }

EXPORT BOOL WINAPI WinGRecommendDIBFormat(BITMAPINFO *format)
{
	if (!format)
		return FALSE;
	ZeroMemory(&format->bmiHeader, sizeof format->bmiHeader);
	format->bmiHeader.biSize = sizeof format->bmiHeader;
	format->bmiHeader.biWidth = 320;
	format->bmiHeader.biHeight = 1;
	format->bmiHeader.biPlanes = 1;
	format->bmiHeader.biBitCount = 8;
	format->bmiHeader.biCompression = BI_RGB;
	return TRUE;
}

EXPORT HBITMAP WINAPI WinGCreateBitmap(HDC device, const BITMAPINFO *format, void **bits)
{
	return CreateDIBSection(device, format, DIB_RGB_COLORS, bits, NULL, 0);
}

EXPORT void *WINAPI WinGGetDIBPointer(HBITMAP bitmap, BITMAPINFO *format)
{
	DIBSECTION section;
	if (GetObjectW(bitmap, sizeof section, &section) != sizeof section)
		return NULL;
	if (format)
		format->bmiHeader = section.dsBmih;
	return section.dsBm.bmBits;
}

EXPORT UINT WINAPI WinGGetDIBColorTable(HDC device, UINT start, UINT count, RGBQUAD *colours) { return GetDIBColorTable(device, start, count, colours); }
EXPORT UINT WINAPI WinGSetDIBColorTable(HDC device, UINT start, UINT count, const RGBQUAD *colours) { return SetDIBColorTable(device, start, count, colours); }

EXPORT BOOL WINAPI WinGBitBlt(HDC to, int x, int y, int width, int height, HDC from, int source_x, int source_y)
{
	return BitBlt(to, x, y, width, height, from, source_x, source_y, SRCCOPY);
}

EXPORT BOOL WINAPI WinGStretchBlt(HDC to, int x, int y, int width, int height, HDC from, int source_x, int source_y, int source_width, int source_height)
{
	const int before = SetStretchBltMode(to, COLORONCOLOR);
	const BOOL done = StretchBlt(to, x, y, width, height, from, source_x, source_y, source_width, source_height, SRCCOPY);
	SetStretchBltMode(to, before);
	return done;
}

EXPORT HPALETTE WINAPI WinGCreateHalftonePalette(void)
{
	const HDC screen = GetDC(NULL);
	const HPALETTE palette = CreateHalftonePalette(screen);
	ReleaseDC(NULL, screen);
	return palette;
}

/* Dispersed dots of the colour below and above each part of the wanted one, of the six steps the halftone palette has. */
EXPORT HBRUSH WINAPI WinGCreateHalftoneBrush(HDC device, COLORREF colour, UINT dither)
{
	static const BYTE order[PATTERN][PATTERN] = {{0, 32, 8, 40, 2, 34, 10, 42}, {48, 16, 56, 24, 50, 18, 58, 26}, {12, 44, 4, 36, 14, 46, 6, 38},
		{60, 28, 52, 20, 62, 30, 54, 22}, {3, 35, 11, 43, 1, 33, 9, 41}, {51, 19, 59, 27, 49, 17, 57, 25}, {15, 47, 7, 39, 13, 45, 5, 37}, {63, 31, 55, 23, 61, 29, 53, 21}};
	const BYTE wanted[3] = {GetBValue(colour), GetGValue(colour), GetRValue(colour)};
	struct {
		BITMAPINFOHEADER header;
		BYTE rows[PATTERN][PATTERN * 3];
	} picture = {{sizeof picture.header, PATTERN, PATTERN, 1, 24}};
	int x, y, part;
	for (y = 0; y < PATTERN; ++y)
		for (x = 0; x < PATTERN; ++x)
			for (part = 0; part < 3; ++part) {
				const int step = wanted[part] * 5, whole = step / 255;
				picture.rows[y][x * 3 + part] = (BYTE)(51 * (whole + (step % 255 * PATTERN * PATTERN > order[y][x] * 255)));
			}
	return CreateDIBPatternBrushPt(&picture, DIB_RGB_COLORS);
}
