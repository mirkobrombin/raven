#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* Drawing the program does not wait for: many calls in a row leave the same pixels as each of them looked at at once, whatever
 * changes between them, on a memory bitmap and from several threads. Returns 0, or the number of the check that failed. */

#define WIDE 320
#define HIGH 240
typedef struct {
	HDC target, picture;
	HBITMAP surface, image;
	HGDIOBJ pens[2], font;
	DWORD pixels[WIDE * HIGH];
} Sheet;

static Sheet sheets[6];
static volatile LONG wrong;
static BOOL prepare(Sheet *sheet)
{
	HDC screen = GetDC(NULL);
	sheet->target = CreateCompatibleDC(screen);
	sheet->picture = CreateCompatibleDC(screen);
	sheet->surface = CreateCompatibleBitmap(screen, WIDE, HIGH);
	sheet->image = CreateCompatibleBitmap(screen, 32, 32);
	ReleaseDC(NULL, screen);
	sheet->pens[0] = CreatePen(PS_SOLID, 1, RGB(200, 30, 60));
	sheet->pens[1] = CreatePen(PS_SOLID, 3, RGB(20, 120, 220));
	sheet->font = CreateFontW(-22, 0, 0, 0, FW_BOLD, TRUE, FALSE, FALSE, 0, 0, 0, 0, 0, L"Arial");
	return SelectObject(sheet->target, sheet->surface) && SelectObject(sheet->picture, sheet->image) &&
		PatBlt(sheet->target, 0, 0, WIDE, HIGH, WHITENESS) && sheet->font != NULL;
}

/* With `look`, a pixel is read after each call, which waits for everything drawn before. */
static BOOL draw(Sheet *sheet, BOOL look)
{
	static const WCHAR words[] = L"The quick brown fox jumps over the lazy dog, then over the quick brown fox and over a hundred and twenty characters.";
	const HDC target = sheet->target;
	BOOL good = TRUE;
#define DRAW(call) do { good = (call) && good; if (look) GetPixel(target, 0, 0); } while (0)
	for (int step = 0; step < 400; ++step) {
		if (step % 50 == 0) SelectObject(target, sheet->pens[step / 50 % 2]);
		if (step % 70 == 0) SelectObject(target, step % 140 ? sheet->font : GetStockObject(SYSTEM_FONT));
		SetTextColor(target, RGB(step, 255 - step % 256, step * 3));
		SetBkMode(target, step % 3 ? TRANSPARENT : OPAQUE);
		DRAW(MoveToEx(target, step % WIDE, step % 17 - 8, NULL));
		DRAW(LineTo(target, WIDE - step, HIGH + 10 - step % 9));
		DRAW(LineTo(target, step * 7 % WIDE, step * 5 % HIGH));
		/* The picture changes right after it is copied. */
		DRAW(PatBlt(sheet->picture, step % 32, 0, 8, 32, step % 2 ? WHITENESS : BLACKNESS));
		DRAW(BitBlt(target, step * 11 % WIDE, step * 13 % HIGH, 32, 32, sheet->picture, 0, 0, SRCCOPY));
		DRAW(PatBlt(sheet->picture, 0, step % 32, 32, 4, DSTINVERT));
		/* The brush goes, and its handle may come back with another color, right after it filled. */
		const HBRUSH brush = step % 4 ? CreateSolidBrush(RGB(step * 5, step, 90)) : (HBRUSH)(COLOR_HIGHLIGHT + 1);
		const RECT area = {step % 90 - 8, step * 3 % HIGH - 4, step % 90 + step % 13, step * 3 % HIGH + 9};
		DRAW(FillRect(target, &area, brush));
		DRAW(FillRect(target, &area, brush));
		if (step % 4) DeleteObject(brush);
		DRAW(TextOutW(target, step % 100, step * 3 % HIGH, words, step % 116 + 1));
		DRAW(ExtTextOutW(target, step % 60, step * 7 % HIGH, 0, NULL, words + step % 40, 12, NULL));
	}
	return good;
}

static BOOL read(Sheet *sheet)
{
	BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), WIDE, -HIGH, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {{0, 0, 0, 0}}};
	return GetDIBits(sheet->target, sheet->surface, 0, HIGH, sheet->pixels, &info, DIB_RGB_COLORS) == HIGH;
}

static DWORD WINAPI thread_draws(LPVOID parameter)
{
	Sheet *sheet = parameter;
	if (!prepare(sheet) || !draw(sheet, FALSE) || !read(sheet)) InterlockedIncrement(&wrong);
	return 0;
}

static BOOL same(const Sheet *first, const Sheet *second)
{
	for (int at = 0; at < WIDE * HIGH; ++at)
		if ((first->pixels[at] ^ second->pixels[at]) & 0xffffff) return FALSE;
	return TRUE;
}

int __stdcall raven_entry(void)
{
	HANDLE threads[4];
	POINT at;
	if (!prepare(&sheets[0]) || !draw(&sheets[0], TRUE) || !read(&sheets[0])) return 1;
	int drawn = 0;
	for (int pixel = 0; pixel < WIDE * HIGH; ++pixel) drawn += (sheets[0].pixels[pixel] & 0xffffff) != 0xffffff;
	if (drawn < WIDE * HIGH / 4) return 2;
	if (!prepare(&sheets[1]) || !draw(&sheets[1], FALSE) || !read(&sheets[1])) return 3;
	if (!same(&sheets[0], &sheets[1])) return 4;
	/* The position a move leaves, and what a context that is no plain one answers. */
	if (!MoveToEx(sheets[1].target, 31, 41, NULL) || !GetCurrentPositionEx(sheets[1].target, &at) || at.x != 31 || at.y != 41) return 5;
	if (!MoveToEx(sheets[1].target, 5, 6, &at) || at.x != 31 || at.y != 41) return 6;
	if (LineTo((HDC)(ULONG_PTR)0x7ff0, 1, 1) || TextOutW((HDC)(ULONG_PTR)0x7ff0, 0, 0, L"a", 1)) return 7;
	DeleteDC(sheets[0].picture);
	if (BitBlt(sheets[0].target, 0, 0, 8, 8, sheets[0].picture, 0, 0, SRCCOPY)) return 8;
	for (int index = 0; index < 4; ++index) threads[index] = CreateThread(NULL, 0, thread_draws, &sheets[index + 2], 0, NULL);
	if (WaitForMultipleObjects(4, threads, TRUE, 60000) != WAIT_OBJECT_0 || wrong) return 9;
	for (int index = 0; index < 4; ++index)
		if (!same(&sheets[0], &sheets[index + 2])) return 10 + index;
	return 0;
}
