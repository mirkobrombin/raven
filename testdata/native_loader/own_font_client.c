/* The fonts a program brings: one added from a file or from memory is what GDI measures and draws with by its name, listed only when it is
 * added for everyone, and gone after as many removals. font.ttf beside the program is a fixed-pitch font, which gets a name nobody has. The
 * exit code is the line of the first check that failed. */
#include <windows.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static const char old_name[] = "Liberation Mono", own_name[] = "Raven Owns Font";
static const WCHAR own_wide[] = L"Raven Owns Font";
static BYTE font[1 << 20];

/* The name in the font's tables, in single bytes and in UTF-16 of the other byte order. */
static void rename_font(BYTE *bytes, DWORD size)
{
	enum { LENGTH = sizeof old_name - 1 };
	for (DWORD at = 0; at + LENGTH * 2 <= size; ++at) {
		int narrow = 0, wide = 0;
		while (narrow < LENGTH && bytes[at + narrow] == old_name[narrow])
			++narrow;
		while (wide < LENGTH && !bytes[at + wide * 2] && bytes[at + wide * 2 + 1] == old_name[wide])
			++wide;
		for (int index = 0; index < LENGTH; ++index)
			if (narrow == LENGTH)
				bytes[at + index] = own_name[index];
			else if (wide == LENGTH)
				bytes[at + index * 2 + 1] = own_name[index];
	}
}

/* Whether the narrow and the wide letters of the font by that name are as wide. */
static int is_fixed(HDC dc, int height, int weight, BOOL italic)
{
	const HFONT made = CreateFontW(height, 0, 0, 0, weight, italic, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, 0, 0, own_wide);
	const HGDIOBJ before = SelectObject(dc, made);
	SIZE narrow = {0}, wide = {0};
	GetTextExtentPoint32W(dc, L"iiiiiiii", 8, &narrow);
	GetTextExtentPoint32W(dc, L"WWWWWWWW", 8, &wide);
	SelectObject(dc, before);
	DeleteObject(made);
	return narrow.cx == wide.cx && narrow.cx;
}

static int CALLBACK count_face(const LOGFONTW *logical, const TEXTMETRICW *metrics, DWORD kind, LPARAM context)
{
	(void)metrics, (void)kind;
	if (!lstrcmpiW(logical->lfFaceName, own_wide))
		++*(int *)context;
	return 1;
}

static int listed(HDC dc)
{
	LOGFONTW every = {.lfCharSet = DEFAULT_CHARSET};
	int count = 0;
	EnumFontFamiliesExW(dc, &every, count_face, (LPARAM)&count, 0);
	return count != 0;
}

/* How many of the pixels a letter covers. */
static int ink(int weight)
{
	enum { SIDE = 64 };
	BITMAPINFO info = {.bmiHeader = {sizeof info.bmiHeader, SIDE, -SIDE, 1, 32, BI_RGB}};
	DWORD *pixels;
	const HDC dc = CreateCompatibleDC(NULL);
	const HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&pixels, NULL, 0);
	const HGDIOBJ kept = SelectObject(dc, bitmap);
	const HFONT made = CreateFontW(-48, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, 0, 0, own_wide);
	const HGDIOBJ before = SelectObject(dc, made);
	int count = 0;
	SetTextColor(dc, RGB(255, 255, 255));
	SetBkMode(dc, TRANSPARENT);
	TextOutW(dc, 4, 4, L"H", 1);
	GdiFlush();
	for (int index = 0; index < SIDE * SIDE; ++index)
		count += (pixels[index] & 0xff) > 128;
	SelectObject(dc, before);
	SelectObject(dc, kept);
	DeleteObject(made);
	DeleteObject(bitmap);
	DeleteDC(dc);
	return count;
}

int raven_entry(void)
{
	WCHAR path[MAX_PATH + 16];
	char narrow_path[MAX_PATH + 16];
	DWORD length = GetModuleFileNameW(NULL, path, MAX_PATH), size, done, faces = 0;
	while (length && path[length - 1] != '\\')
		--length;
	lstrcpyW(path + length, L"font.ttf");
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	CHECK(file != INVALID_HANDLE_VALUE);
	CHECK(ReadFile(file, font, sizeof font, &size, NULL) && size > 1000 && size < sizeof font);
	CloseHandle(file);
	rename_font(font, size);
	lstrcpyW(path + length, L"own.ttf");
	file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	CHECK(file != INVALID_HANDLE_VALUE && WriteFile(file, font, size, &done, NULL) && done == size);
	CloseHandle(file);
	WideCharToMultiByte(CP_ACP, 0, path, -1, narrow_path, sizeof narrow_path, NULL, NULL);

	const HDC dc = CreateCompatibleDC(NULL);
	CHECK(!is_fixed(dc, -20, 400, FALSE) && !listed(dc));
	CHECK(AddFontResourceExW(path, FR_PRIVATE | FR_NOT_ENUM, NULL) == 1);
	CHECK(is_fixed(dc, -20, 400, FALSE) && is_fixed(dc, 30, 400, FALSE) && is_fixed(dc, -20, 700, TRUE) && !listed(dc));
	/* The cell of a positive height is that high, and the family's lone face is thickened for a bold text. */
	const HFONT made = CreateFontW(30, 0, 0, 0, 400, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, 0, 0, own_wide);
	const HGDIOBJ before = SelectObject(dc, made);
	TEXTMETRICW metrics;
	CHECK(GetTextMetricsW(dc, &metrics) && metrics.tmHeight == 30 && !(metrics.tmPitchAndFamily & TMPF_FIXED_PITCH));
	CHECK(GetFontData(dc, 0, 0, NULL, 0) == size);
	WCHAR face[LF_FACESIZE];
	CHECK(GetTextFaceW(dc, LF_FACESIZE, face) && !lstrcmpW(face, own_wide));
	DeleteObject(SelectObject(dc, before));
	const int regular = ink(400), bold = ink(700);
	CHECK(regular > 100 && bold > regular + 20);
	/* Another way of adding is another font to remove. */
	CHECK(!RemoveFontResourceExW(path, FR_PRIVATE, NULL) && is_fixed(dc, -20, 400, FALSE));
	CHECK(RemoveFontResourceExW(path, FR_PRIVATE | FR_NOT_ENUM, NULL) && !is_fixed(dc, -20, 400, FALSE));

	CHECK(AddFontResourceA(narrow_path) == 1 && AddFontResourceW(path) == 1 && listed(dc) && is_fixed(dc, -20, 400, FALSE));
	CHECK(RemoveFontResourceW(path) && is_fixed(dc, -20, 400, FALSE));
	CHECK(RemoveFontResourceA(narrow_path) && !is_fixed(dc, -20, 400, FALSE) && !RemoveFontResourceW(path) && !listed(dc));

	const HANDLE held = AddFontMemResourceEx(font, size, NULL, &faces);
	CHECK(held && faces == 1);
	/* The program may let go of the bytes. */
	SecureZeroMemory(font, size);
	CHECK(is_fixed(dc, -20, 400, FALSE) && !listed(dc));
	CHECK(RemoveFontMemResourceEx(held) && !is_fixed(dc, -20, 400, FALSE));

	CHECK(!AddFontResourceExW(L"C:\\nowhere.ttf", FR_PRIVATE, NULL));
	CHECK(!AddFontResourceExW(L"C:\\Windows", 0, NULL));
	DeleteDC(dc);
	return 0;
}
