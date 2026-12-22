/* Metafiles: drawing recorded on their contexts, what their headers say, and the same picture played back at its size and at others, through
   memory and files, in both formats and from one to the other. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

enum { SIDE = 120 };
static const COLORREF white = RGB(255, 255, 255), red = RGB(255, 0, 0), green = RGB(0, 255, 0), blue = RGB(0, 0, 255);

static HDC canvas;

static void clear(void) { PatBlt(canvas, 0, 0, SIDE, SIDE, WHITENESS); }
static BOOL has(int x, int y, COLORREF color) { return GetPixel(canvas, x, y) == color; }

/* A picture of 60 by 40 pixels: a green box in a red frame, a blue line under it and a small image in the corner. */
static void draw(HDC dc)
{
	HPEN pen = CreatePen(PS_SOLID, 1, red), line = CreatePen(PS_SOLID, 1, blue);
	HBRUSH brush = CreateSolidBrush(green);
	HGDIOBJ old_pen = SelectObject(dc, pen), old_brush = SelectObject(dc, brush);
	Rectangle(dc, 10, 10, 40, 30);
	SelectObject(dc, line);
	MoveToEx(dc, 0, 39, NULL);
	LineTo(dc, 60, 39);
	SelectObject(dc, old_pen);
	SelectObject(dc, old_brush);
	DeleteObject(pen);
	DeleteObject(line);
	DeleteObject(brush);
	HDC memory = CreateCompatibleDC(NULL);
	HBITMAP bitmap = CreateBitmap(8, 8, 1, 32, NULL);
	HGDIOBJ previous = SelectObject(memory, bitmap);
	PatBlt(memory, 0, 0, 8, 8, BLACKNESS);
	SetPixel(memory, 7, 0, red);
	BitBlt(dc, 50, 0, 8, 8, memory, 0, 0, SRCCOPY);
	SelectObject(memory, previous);
	DeleteObject(bitmap);
	DeleteDC(memory);
}

/* The red edge, within the pixel or two that scaling a frame in hundredths of a millimetre moves it by. */
static BOOL edge(int x, int y)
{
	for (int row = y - 2; row <= y + 2; ++row)
		if (has(x, row, red))
			return TRUE;
	return FALSE;
}

/* The picture on the canvas with each of its pixels this many wide, away from the edges where rounding decides. */
static BOOL drawn(int scale)
{
	return has(25 * scale, 20 * scale, green) && has(5 * scale, 20 * scale, white) && has(45 * scale, 20 * scale, white) &&
		edge(25 * scale, 10 * scale) && has(53 * scale, 4 * scale, RGB(0, 0, 0)) && has(30 * scale, 35 * scale, white);
}

typedef struct {
	int records, handles;
	DWORD first, last;
} tally;

static int CALLBACK count_enhanced(HDC dc, HANDLETABLE *table, const ENHMETARECORD *record, int handles, LPARAM data)
{
	tally *seen = (tally *)data;
	if (!seen->records++)
		seen->first = record->iType;
	seen->last = record->iType;
	seen->handles = handles;
	return 1;
}

static int CALLBACK count_plain(HDC dc, HANDLETABLE *table, METARECORD *record, int handles, LPARAM data)
{
	++((tally *)data)->records;
	return 1;
}
