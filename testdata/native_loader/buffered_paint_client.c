/* Buffered painting of uxtheme, into a picture in memory. The exit code is the line of the first check that failed. */
#include <windows.h>
#include <uxtheme.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static DWORD at(const DWORD *pixels, int x, int y)
{
	GdiFlush();
	return pixels[y * 100 + x];
}

static int plain(HDC dc, const DWORD *pixels)
{
	const RECT place = {10, 20, 50, 60};
	RECT box;
	POINT origin;
	RGBQUAD *bits = NULL;
	HDC drawn = NULL;
	int row = 0;
	const HPAINTBUFFER buffer = BeginBufferedPaint(dc, &place, BPBF_TOPDOWNDIB, NULL, &drawn);
	CHECK(buffer && drawn && GetBufferedPaintDC(buffer) == drawn && GetBufferedPaintTargetDC(buffer) == dc);
	CHECK(GetBufferedPaintTargetRect(buffer, &box) == S_OK && EqualRect(&box, &place));
	CHECK(GetBufferedPaintBits(buffer, &bits, &row) == S_OK && bits && row == 40);
	CHECK(GetClipBox(drawn, &box) != ERROR && EqualRect(&box, &place));
	CHECK(GetWindowOrgEx(drawn, &origin) && origin.x == 10 && origin.y == 20);
	CHECK(BufferedPaintClear(buffer, NULL) == S_OK);
	CHECK(PatBlt(drawn, 10, 20, 5, 5, WHITENESS) && GdiFlush());
	CHECK((*(DWORD *)&bits[0] & 0xffffff) == 0xffffff && *(DWORD *)&bits[5] == 0);
	CHECK(BufferedPaintSetAlpha(buffer, NULL, 255) == S_OK);
	CHECK(*(DWORD *)&bits[0] == 0xffffffff && *(DWORD *)&bits[5] == 0xff000000);
	CHECK(at(pixels, 10, 20) == 0);
	CHECK(EndBufferedPaint(buffer, TRUE) == S_OK && !GetBufferedPaintDC(buffer));
	CHECK(at(pixels, 10, 20) == 0xffffffff && at(pixels, 15, 20) == 0xff000000 && at(pixels, 0, 0) == 0);
	return 0;
}

static int blended(HDC dc, const DWORD *pixels)
{
	const RECT place = {10, 20, 50, 60};
	const BLENDFUNCTION half = {AC_SRC_OVER, 0, 128, 0};
	BP_PAINTPARAMS parameters = {sizeof parameters, BPPF_ERASE, NULL, &half};
	HDC drawn = NULL;
	const HPAINTBUFFER buffer = BeginBufferedPaint(dc, &place, BPBF_TOPDOWNDIB, &parameters, &drawn);
	CHECK(buffer && PatBlt(drawn, 30, 30, 5, 5, WHITENESS) && EndBufferedPaint(buffer, TRUE) == S_OK);
	CHECK((at(pixels, 30, 30) & 0xffffff) == 0x808080 && (at(pixels, 10, 20) & 0xffffff) == 0x7f7f7f);
	return 0;
}

static int refused(HDC dc)
{
	const RECT place = {0, 0, 5, 5}, nothing = {5, 5, 5, 5};
	RGBQUAD *bits;
	HDC drawn = dc;
	int row;
	CHECK(!BeginBufferedPaint(dc, &nothing, BPBF_TOPDOWNDIB, NULL, &drawn) && !drawn);
	CHECK(!BeginBufferedPaint(NULL, &place, BPBF_TOPDOWNDIB, NULL, &drawn));
	CHECK(!BeginBufferedPaint(dc, NULL, BPBF_TOPDOWNDIB, NULL, &drawn));
	CHECK(EndBufferedPaint(NULL, TRUE) == E_INVALIDARG);
	CHECK(GetBufferedPaintBits(NULL, &bits, &row) == E_FAIL && BufferedPaintClear(NULL, NULL) == E_FAIL);
	return 0;
}

int raven_entry(void)
{
	const BITMAPINFO format = {.bmiHeader = {sizeof format.bmiHeader, 100, -100, 1, 32, BI_RGB, 0, 0, 0, 0, 0}};
	const HDC dc = CreateCompatibleDC(NULL);
	DWORD *pixels = NULL;
	const HBITMAP bitmap = CreateDIBSection(dc, &format, DIB_RGB_COLORS, (void **)&pixels, NULL, 0);
	int line = !SelectObject(dc, bitmap) || BufferedPaintInit() != S_OK ? __LINE__ : 0;
	if (!line)
		line = plain(dc, pixels);
	if (!line)
		line = blended(dc, pixels);
	if (!line)
		line = refused(dc);
	BufferedPaintUnInit();
	ExitProcess((UINT)line);
}
