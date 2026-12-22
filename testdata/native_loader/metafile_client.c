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

static int check_enhanced(void)
{
	static const WCHAR description[] = L"Program\0Picture\0";
	WCHAR text[32];
	static ENHMETAHEADER header;
	HDC dc = CreateEnhMetaFileW(NULL, NULL, NULL, description);
	if (!dc || GetObjectType(dc) != OBJ_ENHMETADC)
		return 10;
	draw(dc);
	HENHMETAFILE metafile = CloseEnhMetaFile(dc);
	if (!metafile || GetObjectType(metafile) != OBJ_ENHMETAFILE)
		return 11;
	if (GetEnhMetaFileHeader(metafile, sizeof header, &header) < 88 || header.iType != EMR_HEADER || header.dSignature != ENHMETA_SIGNATURE)
		return 12;
	if (header.rclBounds.left != 0 || header.rclBounds.top != 0 || header.rclBounds.right < 58 || header.rclBounds.right > 60 || header.rclBounds.bottom != 39)
		return 13;
	if (GetEnhMetaFileBits(metafile, 0, NULL) != header.nBytes || GetEnhMetaFileDescriptionW(metafile, 32, text) != 17 || text[0] != L'P' || text[8] != L'P' ||
		text[9] != L'i')
		return 14;
	tally seen = {0};
	if (!EnumEnhMetaFile(NULL, metafile, count_enhanced, &seen, NULL) || seen.records != (int)header.nRecords || seen.first != EMR_HEADER ||
		seen.last != EMR_EOF || seen.handles != header.nHandles)
		return 15;
	/* At its own size, at twice that, and with the canvas as it was afterwards. */
	const RECT bounds = {header.rclBounds.left, header.rclBounds.top, header.rclBounds.right + 1, header.rclBounds.bottom + 1};
	RECT twice = {0, 0, bounds.right * 2, bounds.bottom * 2};
	clear();
	SetTextColor(canvas, blue);
	if (!PlayEnhMetaFile(canvas, metafile, &bounds) || !drawn(1))
		return 16;
	clear();
	if (!PlayEnhMetaFile(canvas, metafile, &twice) || !drawn(2) || GetTextColor(canvas) != blue || GetMapMode(canvas) != MM_TEXT)
		return 17;
	/* A copy through its bytes in memory, and one through a file. */
	BYTE *bytes = HeapAlloc(GetProcessHeap(), 0, header.nBytes);
	if (!bytes || GetEnhMetaFileBits(metafile, header.nBytes, bytes) != header.nBytes)
		return 18;
	HENHMETAFILE again = SetEnhMetaFileBits(header.nBytes, bytes);
	clear();
	if (!again || !PlayEnhMetaFile(canvas, again, &bounds) || !drawn(1) || !DeleteEnhMetaFile(again))
		return 19;
	HENHMETAFILE filed = CopyEnhMetaFileW(metafile, L"picture.emf"), read = GetEnhMetaFileW(L"picture.emf");
	clear();
	if (!filed || !read || !PlayEnhMetaFile(canvas, read, &bounds) || !drawn(1) || !DeleteEnhMetaFile(filed) || !DeleteEnhMetaFile(read) ||
		!DeleteFileW(L"picture.emf"))
		return 20;
	bytes[40] ^= 1;
	if (SetEnhMetaFileBits(header.nBytes, bytes) || DeleteEnhMetaFile(read))
		return 21;
	HeapFree(GetProcessHeap(), 0, bytes);
	return DeleteEnhMetaFile(metafile) ? 0 : 22;
}

static int check_plain(void)
{
	tally seen = {0};
	HDC dc = CreateMetaFileW(NULL);
	if (!dc || GetObjectType(dc) != OBJ_METADC)
		return 30;
	draw(dc);
	HMETAFILE metafile = CloseMetaFile(dc);
	const UINT size = metafile ? GetMetaFileBitsEx(metafile, 0, NULL) : 0;
	if (!metafile || GetObjectType(metafile) != OBJ_METAFILE || size < sizeof(METAHEADER))
		return 31;
	BYTE *bytes = HeapAlloc(GetProcessHeap(), 0, size);
	if (!bytes || GetMetaFileBitsEx(metafile, size, bytes) != size)
		return 32;
	const METAHEADER *header = (const METAHEADER *)bytes;
	if (header->mtType != 1 || header->mtHeaderSize != 9 || header->mtVersion != 0x300 || header->mtSize * 2 != size || header->mtNoObjects < 3)
		return 33;
	if (!EnumMetaFile(NULL, metafile, count_plain, (LPARAM)&seen) || seen.records < 10)
		return 34;
	clear();
	if (!PlayMetaFile(canvas, metafile) || !drawn(1))
		return 35;
	/* An enhanced one made from it, one hundredth of a millimetre a unit, comes out at the size asked for. */
	const HDC screen = GetDC(NULL);
	const METAFILEPICT picture = {MM_ANISOTROPIC, MulDiv(60, GetDeviceCaps(screen, HORZSIZE) * 100, GetDeviceCaps(screen, HORZRES)),
		MulDiv(40, GetDeviceCaps(screen, VERTSIZE) * 100, GetDeviceCaps(screen, VERTRES)), NULL};
	ReleaseDC(NULL, screen);
	HENHMETAFILE enhanced = SetWinMetaFileBits(size, bytes, NULL, &picture);
	if (!enhanced || GetObjectType(enhanced) != OBJ_ENHMETAFILE)
		return 36;
	DeleteEnhMetaFile(enhanced);
	HeapFree(GetProcessHeap(), 0, bytes);
	return DeleteMetaFile(metafile) ? 0 : 37;
}

/* An enhanced metafile as one of 16-bit Windows is a picture of it, and carries the original for who turns it back. */
static int check_conversion(void)
{
	HDC dc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL), screen = GetDC(NULL);
	draw(dc);
	HENHMETAFILE metafile = CloseEnhMetaFile(dc);
	const UINT original = GetEnhMetaFileBits(metafile, 0, NULL), size = GetWinMetaFileBits(metafile, 0, NULL, MM_ANISOTROPIC, screen);
	BYTE *bytes = size ? HeapAlloc(GetProcessHeap(), 0, size) : NULL;
	if (!bytes || GetWinMetaFileBits(metafile, size, bytes, MM_ANISOTROPIC, screen) != size)
		return 40;
	WORD sum = 0;
	for (UINT i = 0; i < size / 2; ++i)
		sum += ((const WORD *)bytes)[i];
	HENHMETAFILE back = SetWinMetaFileBits(size, bytes, screen, NULL);
	if (sum || !back || GetEnhMetaFileBits(back, 0, NULL) != original)
		return 41;
	HMETAFILE plain = SetMetaFileBitsEx(size, bytes);
	if (!plain || !DeleteMetaFile(plain))
		return 42;
	ReleaseDC(NULL, screen);
	HeapFree(GetProcessHeap(), 0, bytes);
	return DeleteEnhMetaFile(back) && DeleteEnhMetaFile(metafile) ? 0 : 43;
}

/* The transfers that choose their pixels. */
static int check_masks(void)
{
	static const WORD half[] = {0x00f0, 0x00f0, 0x00f0, 0x00f0, 0x00f0, 0x00f0, 0x00f0, 0x00f0};
	const POINT turned[] = {{40, 10}, {40, 18}, {32, 10}};
	HDC memory = CreateCompatibleDC(NULL);
	HBITMAP bitmap = CreateBitmap(8, 8, 1, 32, NULL), mask = CreateBitmap(8, 8, 1, 1, half);
	HGDIOBJ previous = SelectObject(memory, bitmap);
	HBRUSH brush = CreateSolidBrush(red);
	RECT all = {0, 0, 8, 8};
	FillRect(memory, &all, brush);
	SetPixelV(memory, 0, 0, green);
	clear();
	if (!GdiTransparentBlt(canvas, 0, 0, 16, 16, memory, 0, 0, 8, 8, red) || !has(0, 0, green) || !has(1, 1, green) || !has(2, 2, white))
		return 50;
	clear();
	if (!MaskBlt(canvas, 10, 10, 8, 8, memory, 0, 0, mask, 0, 0, MAKEROP4(SRCCOPY, BLACKNESS)) || !has(10, 10, green) || !has(13, 12, red) ||
		!has(14, 12, RGB(0, 0, 0)) || !has(18, 12, white))
		return 51;
	/* A quarter of a turn: the top edge of the image runs down. */
	clear();
	if (!PlgBlt(canvas, turned, memory, 0, 0, 8, 8, mask, 0, 0) || !has(39, 10, green) || !has(36, 13, red) || !has(36, 14, white) || !has(40, 10, white))
		return 52;
	HRGN region = CreateRectRgn(4, 4, 8, 8);
	clear();
	if (!InvertRgn(canvas, region) || !has(5, 5, RGB(0, 0, 0)) || !has(3, 3, white) || GetROP2(canvas) != R2_COPYPEN)
		return 53;
	previous = (SelectObject(memory, previous), SelectObject(canvas, brush));
	if (!PaintRgn(canvas, region) || !has(5, 5, red) || !has(8, 8, white))
		return 54;
	SelectObject(canvas, previous);
	DeleteObject(region);
	DeleteObject(brush);
	DeleteObject(mask);
	DeleteObject(bitmap);
	DeleteDC(memory);
	return 0;
}

static int check_spacing(void)
{
	SIZE plain, spread, justified;
	XFORM one = {2, 0, 0, 3, 5, 7}, two = {1, 0, 0, 1, 10, 20}, both;
	if (!GetTextExtentPoint32W(canvas, L"a b c", 5, &plain) || SetTextCharacterExtra(canvas, 3) != 0 || !GetTextExtentPoint32W(canvas, L"a b c", 5, &spread) ||
		spread.cx != plain.cx + 15 || SetTextCharacterExtra(canvas, 0) != 3)
		return 60;
	if (!SetTextJustification(canvas, 9, 2) || !GetTextExtentPoint32W(canvas, L"a b c", 5, &justified) || justified.cx != plain.cx + 9 ||
		!SetTextJustification(canvas, 0, 0))
		return 61;
	if (!CombineTransform(&both, &one, &two) || both.eM11 != 2 || both.eM22 != 3 || both.eDx != 15 || both.eDy != 27)
		return 62;
	/* The right and bottom edges belong to a rectangle in the advanced mode. */
	clear();
	Rectangle(canvas, 10, 10, 20, 20);
	if (!has(19, 19, RGB(0, 0, 0)) || !has(20, 20, white) || !SetGraphicsMode(canvas, GM_ADVANCED))
		return 63;
	Rectangle(canvas, 10, 10, 20, 20);
	if (!has(20, 20, RGB(0, 0, 0)) || !has(21, 21, white) || !SetGraphicsMode(canvas, GM_COMPATIBLE))
		return 64;
	return 0;
}

int raven_entry(void)
{
	canvas = CreateCompatibleDC(NULL);
	HBITMAP bitmap = CreateBitmap(SIDE, SIDE, 1, 32, NULL);
	SelectObject(canvas, bitmap);
	int failed = check_enhanced();
	if (!failed)
		failed = check_plain();
	if (!failed)
		failed = check_conversion();
	if (!failed)
		failed = check_masks();
	if (!failed)
		failed = check_spacing();
	return failed;
}
