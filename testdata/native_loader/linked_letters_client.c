/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* How large a letter is drawn that the font lacks: another font takes its place, in a size that fits the cell of the first. What Windows
 * answered is with a font of its own, so that advances may differ a little. */
#include <windows.h>
#include "made_font.h"

static made_font file;

/* The height that is asked for, the cell and ascent that come of it, and the advances of a letter of the font and of an ampersand, an H and two
 * m, which it lacks. */
typedef struct {
	int height, cell, ascent, own, ampersand, capital, two;
} answer;

/* The cell of each font, in thousandths of its size. */
static const struct {
	const WCHAR *name;
	WORD ascent, descent;
	answer answers[11];
} fonts[] = {
	{L"RavenPlain", 900, 250, {
		{-40, 46, 36, 16, 27, 29, 66}, {-60, 69, 54, 24, 40, 43, 100}, {-80, 92, 72, 32, 53, 58, 134}, {-100, 115, 90, 40, 67, 72, 166},
		{-160, 184, 144, 64, 107, 116, 266}, {-200, 230, 180, 80, 133, 144, 334}, {60, 60, 47, 21, 35, 38, 86}, {80, 80, 63, 28, 47, 51, 116},
		{100, 100, 78, 35, 58, 63, 144}, {160, 160, 125, 56, 91, 99, 228}, {200, 200, 157, 70, 113, 123, 284}
	}},
	{L"RavenTall", 1500, 250, {
		{-40, 70, 60, 16, 32, 35, 80}, {-60, 105, 90, 24, 49, 53, 122}, {-80, 140, 120, 32, 65, 71, 164}, {-100, 175, 150, 40, 82, 89, 204},
		{-160, 280, 240, 64, 128, 139, 320}, {-200, 350, 300, 80, 161, 175, 404}, {60, 60, 51, 14, 31, 34, 78}, {80, 80, 69, 18, 36, 39, 90},
		{100, 100, 86, 23, 49, 53, 122}, {160, 160, 137, 37, 75, 81, 186}, {200, 200, 171, 46, 95, 103, 238}
	}},
	{L"RavenShort", 700, 100, {
		{-40, 32, 28, 16, 20, 21, 46}, {-60, 48, 42, 24, 30, 33, 74}, {-80, 64, 56, 32, 40, 43, 100}, {-100, 80, 70, 40, 50, 54, 124},
		{-160, 128, 112, 64, 80, 87, 200}, {-200, 160, 140, 80, 100, 108, 250}, {60, 59, 52, 30, 26, 28, 66}, {80, 80, 70, 40, 35, 38, 86},
		{100, 101, 88, 50, 45, 48, 112}, {160, 160, 140, 80, 71, 77, 176}, {200, 200, 175, 100, 88, 95, 220}
	}}
};

static int checks, failures;

static void check(const answer *wanted, const WCHAR *name, const char *what, int got, int expected, int apart)
{
	char text[160];
	DWORD done;
	++checks;
	if (got >= expected - apart && got <= expected + apart)
		return;
	++failures;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, wsprintfA(text, "FAIL %S %d: %s is %d, not %d\n", name, wanted->height, what, got, expected), &done, NULL);
}

static int advance(HDC canvas, const WCHAR *text)
{
	SIZE size = {0};
	GetTextExtentPoint32W(canvas, text, lstrlenW(text), &size);
	return size.cx;
}

static void set_cell(WORD ascent, WORD descent)
{
	const BYTE *entry = file.bytes + 12;
	while (font_read(entry) != 0x4f532f32)
		entry += 16;
	BYTE *const at = file.bytes + font_read(entry + 8) + 74;
	at[0] = ascent >> 8;
	at[1] = (BYTE)ascent;
	at[2] = descent >> 8;
	at[3] = (BYTE)descent;
}

/* An advance of the font that takes the place, a fifteenth more or less. */
static void check_linked(const answer *wanted, const WCHAR *name, HDC canvas, const WCHAR *text, int expected)
{
	char what[8];
	wsprintfA(what, "%S", text);
	check(wanted, name, what, advance(canvas, text), expected, 1 + expected / 15);
}

void raven_entry(void)
{
	const HDC canvas = CreateCompatibleDC(NULL);
	DWORD count;
	for (int form = 0; form < ARRAYSIZE(fonts); ++form) {
		const WCHAR *const name = fonts[form].name;
		make_font(&file, name, 0);
		set_cell(fonts[form].ascent, fonts[form].descent);
		AddFontMemResourceEx(file.bytes, file.size, NULL, &count);
		for (int at = 0; at < ARRAYSIZE(fonts[form].answers); ++at) {
			const answer *const wanted = &fonts[form].answers[at];
			const HGDIOBJ old = SelectObject(canvas, CreateFontW(wanted->height, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, name));
			TEXTMETRICW metrics;
			GetTextMetricsW(canvas, &metrics);
			check(wanted, name, "the cell", metrics.tmHeight, wanted->cell, 0);
			check(wanted, name, "the ascent", metrics.tmAscent, wanted->ascent, 0);
			check(wanted, name, "A", advance(canvas, L"A"), wanted->own, 0);
			check_linked(wanted, name, canvas, L"&", wanted->ampersand);
			check_linked(wanted, name, canvas, L"H", wanted->capital);
			check_linked(wanted, name, canvas, L"mm", wanted->two);
			DeleteObject(SelectObject(canvas, old));
		}
	}
	if (!failures) {
		char text[40];
		WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, wsprintfA(text, "%d checks passed\n", checks), &count, NULL);
	}
	ExitProcess(failures != 0);
}
