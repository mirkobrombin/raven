// DIB sections made and deleted one after the other: each starts with every pixel clear whatever the one before it left, is drawn on
// by GDI where the program reads it, and shares nothing with a section that is still there. The exit code
// names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

enum { SIDE = 32, HELD = 20 };

static HBITMAP section(int side, DWORD **bits)
{
	static BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), 0, 0, 1, 32, BI_RGB}};
	info.bmiHeader.biWidth = side;
	info.bmiHeader.biHeight = -side;
	*bits = NULL;
	return CreateDIBSection(NULL, &info, DIB_RGB_COLORS, (void **)bits, NULL, 0);
}

static BOOL all(const DWORD *bits, int side, DWORD value)
{
	int index;
	for (index = 0; index < side * side; ++index)
		if (bits[index] != value)
			return FALSE;
	return TRUE;
}

static void fill(DWORD *bits, int side, DWORD value)
{
	int index;
	for (index = 0; index < side * side; ++index)
		bits[index] = value;
}

int raven_entry(void)
{
	static HBITMAP held[HELD];
	static DWORD *pixels[HELD];
	HDC dc = CreateCompatibleDC(NULL);
	DWORD *bits;
	int round, index;
	for (round = 0; round < 200; ++round) {
		const int side = round % 3 == 2 ? SIDE * 4 : SIDE;
		HBITMAP bitmap = section(side, &bits);
		HGDIOBJ old;
		if (!bitmap || !bits)
			return 1;
		if (!all(bits, side, 0))
			return 2;
		old = SelectObject(dc, bitmap);
		if (!SetPixel(dc, 3, 2, RGB(1, 2, 3)) || !GdiFlush() || (bits[2 * side + 3] & 0xffffff) != 0x010203)
			return 3;
		fill(bits, side, 0xff00ff00u + (DWORD)round);
		if (GetPixel(dc, side - 1, side - 1) != RGB(0, 255, round))
			return 4;
		SelectObject(dc, old);
		if (!DeleteObject(bitmap))
			return 5;
	}
	for (index = 0; index < HELD; ++index) {
		if (!(held[index] = section(SIDE, &pixels[index])))
			return 6;
		fill(pixels[index], SIDE, (DWORD)index + 1);
	}
	for (index = 0; index < HELD; index += 2)
		DeleteObject(held[index]);
	for (index = 0; index < HELD; index += 2) {
		if (!(held[index] = section(SIDE, &pixels[index])) || !all(pixels[index], SIDE, 0))
			return 7;
		fill(pixels[index], SIDE, (DWORD)index + 100);
	}
	for (index = 0; index < HELD; ++index)
		if (!all(pixels[index], SIDE, (DWORD)index + (index % 2 ? 1 : 100)))
			return 8;
	for (index = 0; index < HELD; ++index)
		DeleteObject(held[index]);
	DeleteDC(dc);
	return 0;
}
