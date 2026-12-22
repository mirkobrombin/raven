/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: ChooseFont. Three lists show the families, the styles of the family and its sizes; below are the effects, the
 * script and a sample. The control numbers are those of dlgs.h, which programs use in templates and hooks of their own. */
#include "commdlg.h"

typedef struct FontDialog {
	/* The program's request; in the ANSI form the font and the style's name are in its code page. */
	CHOOSEFONTW *request;
	BOOL wide, filling;
	Hook hook;
	HDC dc;
	int dpi;
	LOGFONTW font;
	WCHAR style[LF_FACESIZE];
	int tenths;
	COLORREF color;
	HFONT sample;
} FontDialog;

/* What a style in the list stands for, in its item data. */
#define STYLE(weight, italic, simulated) ((LPARAM)((weight) | (italic) << 16 | (simulated) << 17))

static const BYTE point_sizes[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72};

static const struct { COLORREF color; const WCHAR *name; } named_colors[] = {
	{RGB(0, 0, 0), L"Black"}, {RGB(128, 0, 0), L"Maroon"}, {RGB(0, 128, 0), L"Green"}, {RGB(128, 128, 0), L"Olive"},
	{RGB(0, 0, 128), L"Navy"}, {RGB(128, 0, 128), L"Purple"}, {RGB(0, 128, 128), L"Teal"}, {RGB(128, 128, 128), L"Gray"},
	{RGB(192, 192, 192), L"Silver"}, {RGB(255, 0, 0), L"Red"}, {RGB(0, 255, 0), L"Lime"}, {RGB(255, 255, 0), L"Yellow"},
	{RGB(0, 0, 255), L"Blue"}, {RGB(255, 0, 255), L"Fuchsia"}, {RGB(0, 255, 255), L"Aqua"}, {RGB(255, 255, 255), L"White"},
};

static const struct { BYTE charset; const WCHAR *name; } scripts[] = {
	{ANSI_CHARSET, L"Western"}, {SYMBOL_CHARSET, L"Symbol"}, {SHIFTJIS_CHARSET, L"Japanese"}, {HANGUL_CHARSET, L"Hangul"},
	{JOHAB_CHARSET, L"Hangul(Johab)"}, {GB2312_CHARSET, L"CHINESE_GB2312"}, {CHINESEBIG5_CHARSET, L"CHINESE_BIG5"}, {GREEK_CHARSET, L"Greek"},
	{TURKISH_CHARSET, L"Turkish"}, {HEBREW_CHARSET, L"Hebrew"}, {ARABIC_CHARSET, L"Arabic"}, {BALTIC_CHARSET, L"Baltic"},
	{VIETNAMESE_CHARSET, L"Vietnamese"}, {RUSSIAN_CHARSET, L"Cyrillic"}, {THAI_CHARSET, L"Thai"}, {EASTEUROPE_CHARSET, L"Central European"},
	{MAC_CHARSET, L"Mac"}, {OEM_CHARSET, L"OEM/DOS"},
};

static FontDialog *dialog_of(HWND window) { return GetPropW(window, L"RavenFontDialog"); }
static LRESULT ask(HWND window, int id, UINT message, WPARAM wparam, LPARAM lparam) { return SendDlgItemMessageW(window, id, message, wparam, lparam); }

/* The data of the entry chosen in a list, or the fallback when none is. */
static LPARAM chosen(HWND window, int id, LPARAM fallback)
{
	const LRESULT at = GetDlgItem(window, id) ? ask(window, id, CB_GETCURSEL, 0, 0) : CB_ERR;
	return at == CB_ERR ? fallback : ask(window, id, CB_GETITEMDATA, (WPARAM)at, 0);
}

static void add_entry(HWND window, int id, const WCHAR *text, LPARAM data)
{
	const LRESULT at = ask(window, id, CB_ADDSTRING, 0, (LPARAM)text);
	if (at >= 0)
		ask(window, id, CB_SETITEMDATA, (WPARAM)at, data);
}

/* A size in tenths of a point as it is typed: 10, or 10.5. */
static void size_text(int tenths, WCHAR *text) { wsprintfW(text, tenths % 10 ? L"%d.%d" : L"%d", tenths / 10, tenths % 10); }

static int size_value(const WCHAR *text)
{
	int value = 0;
	while (*text == L' ')
		++text;
	for (; *text >= L'0' && *text <= L'9' && value < 100000; ++text)
		value = value * 10 + (*text - L'0') * 10;
	return (*text == L'.' || *text == L',') && text[1] >= L'0' && text[1] <= L'9' ? value + text[1] - L'0' : value;
}
