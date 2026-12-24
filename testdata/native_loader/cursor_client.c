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
