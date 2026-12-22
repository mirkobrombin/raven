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

/* ----- The lists ----- */

typedef struct Listing {
	HWND window;
	FontDialog *dialog;
	/* The styles met, and whether the family has outlines, which can be made bold or slanted. */
	BOOL scalable, met[4];
} Listing;

static BOOL wanted(const FontDialog *dialog, const LOGFONTW *font, const TEXTMETRICW *metric, DWORD type)
{
	const DWORD flags = dialog->request->Flags;
	const BOOL outline = (type & TRUETYPE_FONTTYPE) != 0 || (metric->tmPitchAndFamily & TMPF_VECTOR) != 0;
	return !(flags & CF_FIXEDPITCHONLY && (font->lfPitchAndFamily & 3) != FIXED_PITCH) && !(flags & CF_TTONLY && !(type & TRUETYPE_FONTTYPE)) &&
		!(flags & CF_SCALABLEONLY && !outline) && !(flags & CF_NOVERTFONTS && font->lfFaceName[0] == L'@') &&
		!(flags & CF_SCRIPTSONLY && (font->lfCharSet == SYMBOL_CHARSET || font->lfCharSet == OEM_CHARSET)) &&
		!(flags & CF_NOVECTORFONTS && !(type & (TRUETYPE_FONTTYPE | RASTER_FONTTYPE))) &&
		!(flags & CF_SELECTSCRIPT && font->lfCharSet != dialog->font.lfCharSet);
}

static int CALLBACK each_family(const LOGFONTW *font, const TEXTMETRICW *metric, DWORD type, LPARAM parameter)
{
	const Listing *listing = (const Listing *)parameter;
	if (wanted(listing->dialog, font, metric, type) && ask(listing->window, cmb1, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)font->lfFaceName) == CB_ERR)
		add_entry(listing->window, cmb1, font->lfFaceName, (LPARAM)type);
	return 1;
}

static int CALLBACK each_style(const LOGFONTW *font, const TEXTMETRICW *metric, DWORD type, LPARAM parameter)
{
	static const WCHAR *const names[4] = {L"Regular", L"Bold", L"Italic", L"Bold Italic"};
	Listing *listing = (Listing *)parameter;
	const BOOL bold = font->lfWeight >= FW_SEMIBOLD, italic = font->lfItalic != 0, plain = font->lfWeight == FW_NORMAL || font->lfWeight == FW_BOLD;
	const WCHAR *name = ((const ENUMLOGFONTEXW *)font)->elfStyle;
	listing->scalable |= (type & TRUETYPE_FONTTYPE) != 0;
	if (!(type & TRUETYPE_FONTTYPE) || !*name)
		name = names[bold + italic * 2];
	if (plain)
		listing->met[bold + italic * 2] = TRUE;
	const LPARAM data = STYLE(font->lfWeight, italic, 0);
	for (int at = (int)ask(listing->window, cmb2, CB_GETCOUNT, 0, 0) - 1; at >= 0; --at)
		if (ask(listing->window, cmb2, CB_GETITEMDATA, (WPARAM)at, 0) == data)
			return 1;
	add_entry(listing->window, cmb2, name, data);
	return 1;
}

static int CALLBACK each_size(const LOGFONTW *font, const TEXTMETRICW *metric, DWORD type, LPARAM parameter)
{
	const Listing *listing = (const Listing *)parameter;
	const int tenths = MulDiv(metric->tmHeight - metric->tmInternalLeading, 720, listing->dialog->dpi) / 10 * 10;
	WCHAR text[16];
	size_text(tenths, text);
	if (ask(listing->window, cmb3, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)text) == CB_ERR)
		add_entry(listing->window, cmb3, text, tenths);
	return 1;
}

static int CALLBACK each_script(const LOGFONTW *font, const TEXTMETRICW *metric, DWORD type, LPARAM parameter)
{
	const Listing *listing = (const Listing *)parameter;
	for (int index = 0; index < (int)ARRAYSIZE(scripts); ++index)
		if (scripts[index].charset == font->lfCharSet && ask(listing->window, cmb5, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)scripts[index].name) == CB_ERR)
			add_entry(listing->window, cmb5, scripts[index].name, font->lfCharSet);
	return 1;
}

static void each_font(Listing *listing, const WCHAR *family, FONTENUMPROCW proc)
{
	LOGFONTW filter;
	ZeroMemory(&filter, sizeof filter);
	filter.lfCharSet = listing->dialog->request->Flags & CF_SELECTSCRIPT ? listing->dialog->font.lfCharSet : DEFAULT_CHARSET;
	lstrcpynW(filter.lfFaceName, family, LF_FACESIZE);
	EnumFontFamiliesExW(listing->dialog->dc, &filter, proc, (LPARAM)listing, 0);
}
