/* Cursors of the program: loaded from its resources and from files, measured, copied, drawn and given to a class. The exit code names the
   first check that failed. With "still" or "animated" it shows a window under such a cursor instead, for scripts/native-cursor.py. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

enum { side = 32, picture_size = 40 + 8 + side * 4 * 2, cursor_size = 22 + picture_size };

static BYTE file[2048];
static DWORD length;
static HCURSOR block;

static void put(DWORD value, DWORD size)
{
	while (size--) {
		file[length++] = (BYTE)value;
		value >>= 8;
	}
}

static void name(const char *text)
{
	while (*text)
		file[length++] = (BYTE)*text++;
}

/* A cursor file with one picture of a single colour and its hot spot at (5, 7). */
static void put_cursor(COLORREF color)
{
	put(0, 2);
	put(2, 2);
	put(1, 2);
	put(side | side << 8, 4);
	put(5, 2);
	put(7, 2);
	put(picture_size, 4);
	put(22, 4);
	put(40, 4);
	put(side, 4);
	put(side * 2, 4);
	put(1, 2);
	put(1, 2);
	for (int field = 0; field < 4; ++field)
		put(0, 4);
	put(2, 4);
	put(0, 4);
	put(0, 4);
	put((DWORD)GetBValue(color) | (DWORD)GetGValue(color) << 8 | (DWORD)GetRValue(color) << 16, 4);
	for (int row = 0; row < side; ++row)
		put(0xffffffff, 4);
	for (int row = 0; row < side; ++row)
		put(0, 4);
}

/* Two pictures, magenta and cyan, that take turns every 24 sixtieths of a second. */
static void put_animated(void)
{
	const DWORD frames = 4 + 2 * (8 + cursor_size);
	name("RIFF");
	put(4 + 8 + 36 + 8 + frames, 4);
	name("ACONanih");
	put(36, 4);
	put(36, 4);
	put(2, 4);
	put(2, 4);
	for (int field = 0; field < 4; ++field)
		put(0, 4);
	put(24, 4);
	put(1, 4);
	name("LIST");
	put(frames, 4);
	name("framicon");
	put(cursor_size, 4);
	put_cursor(RGB(255, 0, 255));
	name("icon");
	put(cursor_size, 4);
	put_cursor(RGB(0, 255, 255));
}

static HCURSOR from_file(const WCHAR *leaf, BOOL animated)
{
	WCHAR path[MAX_PATH + 32];
	GetTempPathW(MAX_PATH, path);
	lstrcatW(path, leaf);
	length = 0;
	if (animated)
		put_animated();
	else
		put_cursor(RGB(255, 0, 255));
	DWORD written = 0;
	const HANDLE handle = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(handle, file, length, &written, NULL);
	CloseHandle(handle);
	const HCURSOR cursor = written == length ? LoadCursorFromFileW(path) : NULL;
	DeleteFileW(path);
	return cursor;
}

static BOOL is(HCURSOR cursor, LONG size, DWORD x, DWORD y)
{
	ICONINFO info;
	BITMAP bitmap = {0};
	if (!cursor || !GetIconInfo(cursor, &info))
		return FALSE;
	GetObjectW(info.hbmMask, sizeof bitmap, &bitmap);
	const LONG height = info.hbmColor ? bitmap.bmHeight : bitmap.bmHeight / 2;
	DeleteObject(info.hbmMask);
	if (info.hbmColor)
		DeleteObject(info.hbmColor);
	return !info.fIcon && info.xHotspot == x && info.yHotspot == y && bitmap.bmWidth == size && height == size;
}

static BOOL shown(HCURSOR cursor, DWORD flags)
{
	CURSORINFO info = {sizeof info, 0, NULL, {0, 0}};
	return GetCursorInfo(&info) && info.hCursor == cursor && info.flags == flags;
}

static BOOL drawn(HCURSOR cursor)
{
	const HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
	const HBITMAP bitmap = CreateCompatibleBitmap(screen, side, side);
	const HGDIOBJ old = SelectObject(dc, bitmap);
	const BOOL result = DrawIconEx(dc, 0, 0, cursor, side, side, 0, NULL, DI_NORMAL) && GetPixel(dc, 20, 20) == RGB(255, 0, 255);
	SelectObject(dc, old);
	DeleteObject(bitmap);
	DeleteDC(dc);
	ReleaseDC(NULL, screen);
	return result;
}

static int check(HINSTANCE instance)
{
	const HCURSOR arrow = LoadCursorW(NULL, (const WCHAR *)IDC_ARROW), hand = LoadCursorW(NULL, (const WCHAR *)IDC_HAND);
	if (!is(block, side, 8, 12))
		return 1;
	if (LoadCursorW(instance, MAKEINTRESOURCEW(7)) != block || LoadCursorA(instance, MAKEINTRESOURCEA(7)) != block)
		return 2;
	if (!is(LoadCursorW(instance, L"SQUARE"), side, 8, 12) || !is(LoadCursorA(instance, "square"), side, 8, 12))
		return 3;
	if (LoadCursorW(instance, MAKEINTRESOURCEW(99)))
		return 4;
	const HCURSOR own = LoadImageW(instance, MAKEINTRESOURCEW(7), IMAGE_CURSOR, 0, 0, 0);
	if (own == block || !is(own, 8, 2, 3))
		return 5;
	if (!DestroyCursor(own) || is(own, 8, 2, 3) || !DestroyCursor(block) || !is(block, side, 8, 12))
		return 6;
	if (!is(LoadImageA(instance, "SQUARE", IMAGE_CURSOR, 16, 16, 0), 16, 4, 6))
		return 7;
	if (!is(CopyImage(block, IMAGE_CURSOR, 16, 16, 0), 16, 4, 6) || !is(CopyIcon(block), side, 8, 12))
		return 8;
	if (!is(arrow, side, 0, 0) || !hand || hand == arrow || !CopyIcon(hand) || !DestroyCursor(hand) || !CopyIcon(hand))
		return 9;
	SetCursor(arrow);
	if (SetCursor(block) != arrow || GetCursor() != block || !shown(block, CURSOR_SHOWING))
		return 10;
	if (ShowCursor(FALSE) != -1 || !shown(block, 0) || ShowCursor(TRUE) != 0)
		return 11;
	if (!is(from_file(L"raven-still.cur", FALSE), side, 5, 7) || !is(from_file(L"raven-moving.ani", TRUE), side, 5, 7))
		return 12;
	if (LoadCursorFromFileW(L"C:\\no-such-cursor.cur") || GetLastError() != ERROR_FILE_NOT_FOUND)
		return 13;
	if (!drawn(block))
		return 14;
	const HRSRC group = FindResourceW(instance, MAKEINTRESOURCEW(7), (const WCHAR *)RT_GROUP_CURSOR);
	const int chosen = LookupIconIdFromDirectoryEx(LockResource(LoadResource(instance, group)), FALSE, 0, 0, 0);
	if (!chosen || !FindResourceW(instance, MAKEINTRESOURCEW(chosen), (const WCHAR *)RT_CURSOR))
		return 15;
	return 0;
}

static BOOL busy;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_TIMER)
		PostQuitMessage(0);
	const LRESULT result = DefWindowProcW(window, message, wparam, lparam);
	if (message == WM_SETCURSOR && busy) {
		/* An animated cursor moves on while the program does not look at its messages. */
		busy = FALSE;
		OutputDebugStringA("Cursor program busy\n");
		Sleep(6000);
	}
	return result;
}

int raven_entry(void)
{
	const HINSTANCE instance = GetModuleHandleW(NULL);
	const WCHAR *line = GetCommandLineW();
	WCHAR mode = 0;
	while (*line)
		mode = *line++;
	block = LoadCursorW(instance, MAKEINTRESOURCEW(7));
	const BOOL still = mode == L'l', animated = mode == L'd';
	WNDCLASSW class = {0};
	class.lpfnWndProc = procedure;
	class.hInstance = instance;
	class.lpszClassName = L"RavenCursor";
	class.hCursor = animated ? from_file(L"raven-moving.ani", TRUE) : block;
	class.hbrBackground = CreateSolidBrush(RGB(0, 255, 0));
	if (!RegisterClassW(&class))
		return 20;
	if (!still && !animated)
		return check(instance);
	const HWND window = CreateWindowExW(0, class.lpszClassName, L"Cursor", WS_OVERLAPPEDWINDOW, 0, 0, 600, 400, NULL, NULL, instance, NULL);
	if (!window || (HCURSOR)GetClassLongPtrW(window, GCLP_HCURSOR) != class.hCursor)
		return 21;
	busy = animated;
	ShowWindow(window, SW_MAXIMIZE);
	UpdateWindow(window);
	SetTimer(window, 1, 25000, NULL);
	OutputDebugStringA("Cursor window shown\n");
	MSG message;
	while (GetMessageW(&message, NULL, 0, 0) > 0)
		DispatchMessageW(&message);
	return 0;
}
