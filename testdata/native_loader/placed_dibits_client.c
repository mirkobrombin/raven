#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* Bitmaps placed at their own size on a surface of 32 bits and on one of 24, which leave the same colours: whole and in bands, from both
 * row orders, past the edges and under a clip. Returns 0, or the number of the check that failed. */

#define SIZE 64
#define WIDE 40
#define HIGH 30

static DWORD image[WIDE * HIGH];

static HDC surface(WORD bits, void **pixels)
{
	BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), SIZE, -SIZE, 1, bits, BI_RGB}};
	const HDC dc = CreateCompatibleDC(NULL);
	SelectObject(dc, CreateDIBSection(dc, &info, DIB_RGB_COLORS, pixels, NULL, 0));
	return dc;
}

static int draw(HDC dc, int which, LONG height)
{
	const BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), WIDE, height, 1, 32, BI_RGB}};
	switch (which) {
	case 0: return SetDIBitsToDevice(dc, 5, 7, WIDE, HIGH, 0, 0, 0, HIGH, image, &info, DIB_RGB_COLORS);
	case 1: return SetDIBitsToDevice(dc, -9, 50, 31, 22, 4, 3, 0, HIGH, image, &info, DIB_RGB_COLORS);
	case 2: return SetDIBitsToDevice(dc, 10, 2, WIDE, HIGH, 0, 0, 12, 9, image, &info, DIB_RGB_COLORS);
	case 3: return SetDIBitsToDevice(dc, 40, -6, WIDE, 25, -3, 2, 4, 100, image, &info, DIB_RGB_COLORS);
	case 4: return StretchDIBits(dc, 3, 3, WIDE, HIGH, 0, 0, WIDE, HIGH, image, &info, DIB_RGB_COLORS, SRCCOPY);
	default: return StretchDIBits(dc, 30, -4, 25, 20, 6, 5, 25, 20, image, &info, DIB_RGB_COLORS, SRCCOPY);
	}
}

void raven_entry(void)
{
	BYTE *deep, *plain;
	const HDC first = surface(32, (void **)&deep), second = surface(24, (void **)&plain);
	int failed = 0;
	for (DWORD at = 0; at < WIDE * HIGH; ++at) image[at] = (at * 2654435761u) | 0x010101;
	for (int round = 0; round < 24 && !failed; ++round) {
		const int which = round % 6;
		const LONG height = round / 6 % 2 ? HIGH : -HIGH;
		PatBlt(first, 0, 0, SIZE, SIZE, BLACKNESS);
		PatBlt(second, 0, 0, SIZE, SIZE, BLACKNESS);
		if (round == 12) {
			const HRGN clip = CreateEllipticRgn(4, 1, 60, 58);
			SelectClipRgn(first, clip);
			SelectClipRgn(second, clip);
		}
		if (draw(first, which, height) != draw(second, which, height)) failed = 100 + round;
		GdiFlush();
		int drawn = 0;
		for (int at = 0; at < SIZE * SIZE && !failed; ++at) {
			const BYTE *a = deep + at * 4, *b = plain + at / SIZE * (SIZE * 3) + at % SIZE * 3;
			if (a[0] != b[0] || a[1] != b[1] || a[2] != b[2]) failed = 1 + round;
			drawn += a[0] != 0;
		}
		if (!drawn && !failed) failed = 50 + round;
	}
	ExitProcess((UINT)failed);
}
