/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: ChooseFont. Three lists show the families, the styles of the family and its sizes; below are the effects, the
 * script and a sample. The control numbers are those of dlgs.h, which programs use in templates and hooks of their own. */
#include "commdlg.h"
#include <stddef.h>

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

/* Chooses the entry with this data; the first one when there is none and one has to be chosen. */
static void choose_data(HWND window, int id, LPARAM data, BOOL any)
{
	for (int at = (int)ask(window, id, CB_GETCOUNT, 0, 0) - 1; at >= 0; --at)
		if (ask(window, id, CB_GETITEMDATA, (WPARAM)at, 0) == data) {
			ask(window, id, CB_SETCURSEL, (WPARAM)at, 0);
			return;
		}
	if (any)
		ask(window, id, CB_SETCURSEL, 0, 0);
}

/* The sample is written in the font as it stands. */
static void show_sample(HWND window, FontDialog *dialog)
{
	LOGFONTW font = dialog->font;
	const HFONT before = dialog->sample;
	font.lfHeight = -MulDiv(dialog->tenths, dialog->dpi, 720);
	dialog->sample = CreateFontIndirectW(&font);
	ask(window, stc5, WM_SETFONT, (WPARAM)dialog->sample, TRUE);
	if (before)
		DeleteObject(before);
}

/* The styles, sizes and scripts of the chosen family, keeping the ones that were chosen when it has them. */
static void show_family(HWND window, FontDialog *dialog)
{
	Listing listing = {window, dialog};
	static const WCHAR *const names[4] = {L"Regular", L"Bold", L"Italic", L"Bold Italic"};
	const BOOL bold = dialog->font.lfWeight >= FW_SEMIBOLD, italic = dialog->font.lfItalic != 0;
	WCHAR text[16];
	dialog->filling = TRUE;
	for (int id = cmb2; id <= cmb5; ++id)
		if (id != cmb4)
			ask(window, id, CB_RESETCONTENT, 0, 0);
	each_font(&listing, dialog->font.lfFaceName, each_style);
	for (int index = 0; index < 4; ++index)
		if (listing.scalable && !listing.met[index] && !(dialog->request->Flags & CF_NOSIMULATIONS))
			add_entry(window, cmb2, names[index], STYLE(index & 1 ? FW_BOLD : FW_NORMAL, index >> 1, 1));
	if (listing.scalable) {
		for (int index = 0; index < (int)sizeof point_sizes; ++index) {
			const int size = point_sizes[index];
			if (dialog->request->Flags & CF_LIMITSIZE && (size < dialog->request->nSizeMin || size > dialog->request->nSizeMax))
				continue;
			size_text(size * 10, text);
			add_entry(window, cmb3, text, size * 10);
		}
	} else {
		each_font(&listing, dialog->font.lfFaceName, each_size);
	}
	each_font(&listing, dialog->font.lfFaceName, each_script);
	choose_data(window, cmb2, STYLE(dialog->font.lfWeight, italic, 0), FALSE);
	for (int simulated = 0; simulated < 2 && ask(window, cmb2, CB_GETCURSEL, 0, 0) == CB_ERR; ++simulated)
		choose_data(window, cmb2, STYLE(bold ? FW_BOLD : FW_NORMAL, italic, simulated), simulated);
	choose_data(window, cmb5, dialog->font.lfCharSet, TRUE);
	size_text(dialog->tenths, text);
	choose_data(window, cmb3, dialog->tenths, FALSE);
	SetDlgItemTextW(window, cmb3, text);
	dialog->filling = FALSE;
}

/* What the controls say becomes the font. */
static void read_controls(HWND window, FontDialog *dialog)
{
	WCHAR text[16];
	const LPARAM style = chosen(window, cmb2, STYLE(FW_NORMAL, 0, 0));
	const LRESULT at = ask(window, cmb2, CB_GETCURSEL, 0, 0), size = ask(window, cmb3, CB_GETCURSEL, 0, 0);
	dialog->font.lfWeight = LOWORD(style);
	dialog->font.lfItalic = (style >> 16 & 1) != 0;
	dialog->style[0] = 0;
	if (at != CB_ERR && ask(window, cmb2, CB_GETLBTEXTLEN, (WPARAM)at, 0) < LF_FACESIZE)
		ask(window, cmb2, CB_GETLBTEXT, (WPARAM)at, (LPARAM)dialog->style);
	/* A size picked in the list is told before the field shows it. */
	GetDlgItemTextW(window, cmb3, text, ARRAYSIZE(text));
	dialog->tenths = dialog->filling && size != CB_ERR ? (int)chosen(window, cmb3, 0) : size_value(text);
	dialog->font.lfCharSet = (BYTE)chosen(window, cmb5, dialog->font.lfCharSet);
	if (dialog->request->Flags & CF_EFFECTS) {
		dialog->font.lfStrikeOut = IsDlgButtonChecked(window, chx1) == BST_CHECKED;
		dialog->font.lfUnderline = IsDlgButtonChecked(window, chx2) == BST_CHECKED;
		dialog->color = (COLORREF)chosen(window, cmb4, dialog->color);
	}
}

static void hide_unless(HWND window, int id, BOOL shown)
{
	if (!shown && GetDlgItem(window, id))
		ShowWindow(GetDlgItem(window, id), SW_HIDE);
}

static void start(HWND window, FontDialog *dialog)
{
	const DWORD flags = dialog->request->Flags;
	Listing listing = {window, dialog};
	SetPropW(window, L"RavenFontDialog", dialog);
	dialog->filling = TRUE;
	each_font(&listing, L"", each_family);
	for (int index = 0; index < 16; ++index)
		add_entry(window, cmb4, named_colors[index].name, named_colors[index].color);
	/* A color that has no name is offered all the same. */
	choose_data(window, cmb4, dialog->color, FALSE);
	if (ask(window, cmb4, CB_GETCURSEL, 0, 0) == CB_ERR) {
		add_entry(window, cmb4, L"Custom", dialog->color);
		choose_data(window, cmb4, dialog->color, TRUE);
	}
	CheckDlgButton(window, chx1, dialog->font.lfStrikeOut ? BST_CHECKED : BST_UNCHECKED);
	CheckDlgButton(window, chx2, dialog->font.lfUnderline ? BST_CHECKED : BST_UNCHECKED);
	static const int effects[] = {grp1, chx1, chx2, stc4, cmb4};
	for (int index = 0; index < 5; ++index)
		hide_unless(window, effects[index], (flags & CF_EFFECTS) != 0);
	hide_unless(window, psh3, (flags & CF_APPLY) != 0);
	hide_unless(window, pshHelp, (flags & CF_SHOWHELP) != 0);
	if (flags & (CF_NOSCRIPTSEL | CF_SELECTSCRIPT) && GetDlgItem(window, cmb5))
		EnableWindow(GetDlgItem(window, cmb5), FALSE);
	LRESULT at = ask(window, cmb1, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)dialog->font.lfFaceName);
	if (at == CB_ERR)
		at = 0;
	if (ask(window, cmb1, CB_GETLBTEXTLEN, (WPARAM)at, 0) < LF_FACESIZE)
		ask(window, cmb1, CB_GETLBTEXT, (WPARAM)at, (LPARAM)dialog->font.lfFaceName);
	ask(window, cmb1, CB_SETCURSEL, (WPARAM)at, 0);
	show_family(window, dialog);
	if (flags & CF_USESTYLE) {
		const LRESULT style = ask(window, cmb2, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)dialog->style);
		if (style != CB_ERR)
			ask(window, cmb2, CB_SETCURSEL, (WPARAM)style, 0);
	}
	read_controls(window, dialog);
	show_sample(window, dialog);
	if (flags & CF_NOFACESEL)
		ask(window, cmb1, CB_SETCURSEL, (WPARAM)-1, 0);
	if (flags & CF_NOSTYLESEL)
		ask(window, cmb2, CB_SETCURSEL, (WPARAM)-1, 0);
	if (flags & CF_NOSIZESEL) {
		ask(window, cmb3, CB_SETCURSEL, (WPARAM)-1, 0);
		SetDlgItemTextW(window, cmb3, L"");
	}
}

/* Writes the font into the program's request, in its character set. */
static void give(FontDialog *dialog, CHOOSEFONTW *request)
{
	const LOGFONTW *font = &dialog->font;
	request->iPointSize = dialog->tenths;
	if (request->Flags & CF_EFFECTS)
		request->rgbColors = dialog->color;
	if (dialog->wide) {
		*request->lpLogFont = *font;
	} else {
		LOGFONTA *narrow = (LOGFONTA *)request->lpLogFont;
		CopyMemory(narrow, font, offsetof(LOGFONTA, lfFaceName));
		narrow_into(narrow->lfFaceName, LF_FACESIZE, font->lfFaceName);
	}
	if (request->Flags & CF_USESTYLE && request->lpszStyle) {
		if (dialog->wide)
			lstrcpyW(request->lpszStyle, dialog->style);
		else
			narrow_into((char *)request->lpszStyle, LF_FACESIZE, dialog->style);
	}
}

/* Takes the font of the controls, unless something is missing or out of the limits, which is said. */
static BOOL accept_font(HWND window, FontDialog *dialog)
{
	CHOOSEFONTW *request = dialog->request;
	const WCHAR *wrong = NULL;
	WCHAR text[96];
	read_controls(window, dialog);
	if (request->Flags & CF_FORCEFONTEXIST && ask(window, cmb1, CB_GETCURSEL, 0, 0) == CB_ERR)
		wrong = L"There is no font with that name.\nChoose a font from the list of fonts.";
	else if (request->Flags & CF_FORCEFONTEXIST && ask(window, cmb2, CB_GETCURSEL, 0, 0) == CB_ERR)
		wrong = L"This font is not available in that style.\nChoose a style from the list of styles.";
	else if (dialog->tenths <= 0)
		wrong = L"Size must be a number.";
	if (request->Flags & CF_LIMITSIZE && (dialog->tenths < request->nSizeMin * 10 || dialog->tenths > request->nSizeMax * 10)) {
		wsprintfW(text, L"Size must be between %d and %d points.", request->nSizeMin, request->nSizeMax);
		wrong = text;
	}
	if (wrong) {
		MessageBoxW(window, wrong, L"Font", MB_OK | MB_ICONINFORMATION);
		return FALSE;
	}
	const LPARAM style = chosen(window, cmb2, 0), type = chosen(window, cmb1, 0);
	dialog->font.lfHeight = -MulDiv(dialog->tenths, dialog->dpi, 720);
	dialog->font.lfWidth = 0;
	give(dialog, request);
	request->nFontType = (WORD)((type & 7) | (request->Flags & CF_SCREENFONTS ? SCREEN_FONTTYPE : 0) | (style >> 17 & 1 ? SIMULATED_FONTTYPE : 0) |
		(dialog->font.lfWeight > FW_MEDIUM ? BOLD_FONTTYPE : 0) | (dialog->font.lfItalic ? ITALIC_FONTTYPE : 0) |
		(dialog->font.lfWeight <= FW_MEDIUM && !dialog->font.lfItalic ? REGULAR_FONTTYPE : 0));
	return TRUE;
}

static BOOL command(HWND window, FontDialog *dialog, int id, int code)
{
	switch (id) {
	case IDOK:
		if (accept_font(window, dialog))
			EndDialog(window, IDOK);
		return TRUE;
	case IDCANCEL:
		EndDialog(window, IDCANCEL);
		return TRUE;
	case pshHelp:
		ask_help(window, dialog->request->hwndOwner, dialog->request);
		return TRUE;
	case chx1:
	case chx2:
		read_controls(window, dialog);
		show_sample(window, dialog);
		return TRUE;
	}
	if (id < cmb1 || id > cmb5 || dialog->filling || (code != CBN_SELCHANGE && code != CBN_EDITCHANGE))
		return FALSE;
	const LRESULT family = ask(window, cmb1, CB_GETCURSEL, 0, 0);
	if (id == cmb1 && code == CBN_EDITCHANGE) {
		/* A name typed whole chooses its family. */
		WCHAR name[LF_FACESIZE];
		GetDlgItemTextW(window, cmb1, name, LF_FACESIZE);
		const LRESULT at = ask(window, cmb1, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)name);
		if (at == CB_ERR)
			return TRUE;
		lstrcpyW(dialog->font.lfFaceName, name);
		show_family(window, dialog);
	} else if (id == cmb1 && family != CB_ERR && ask(window, cmb1, CB_GETLBTEXTLEN, (WPARAM)family, 0) < LF_FACESIZE) {
		ask(window, cmb1, CB_GETLBTEXT, (WPARAM)family, (LPARAM)dialog->font.lfFaceName);
		show_family(window, dialog);
	}
	dialog->filling = id == cmb3 && code == CBN_SELCHANGE;
	read_controls(window, dialog);
	dialog->filling = FALSE;
	show_sample(window, dialog);
	if (id == cmb4)
		InvalidateRect(GetDlgItem(window, stc5), NULL, TRUE);
	return TRUE;
}

static void load_font(FontDialog *dialog, const void *font)
{
	if (dialog->wide) {
		dialog->font = *(const LOGFONTW *)font;
	} else {
		const LOGFONTA *narrow = font;
		CopyMemory(&dialog->font, narrow, offsetof(LOGFONTA, lfFaceName));
		MultiByteToWideChar(CP_ACP, 0, narrow->lfFaceName, -1, dialog->font.lfFaceName, LF_FACESIZE);
	}
	if (!dialog->font.lfWeight)
		dialog->font.lfWeight = FW_NORMAL;
	const int height = dialog->font.lfHeight < 0 ? -dialog->font.lfHeight : dialog->font.lfHeight;
	/* To the nearest half point, which heights in pixels cannot tell apart. */
	dialog->tenths = height ? (MulDiv(height, 1440, dialog->dpi) + 5) / 10 * 5 : 100;
}

static INT_PTR CALLBACK font_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	FontDialog *dialog = dialog_of(window);
	if (message == WM_INITDIALOG) {
		dialog = (FontDialog *)lparam;
		start(window, dialog);
		return dialog->hook ? (INT_PTR)dialog->hook(window, message, wparam, (LPARAM)dialog->request) : TRUE;
	}
	if (!dialog)
		return FALSE;
	if (dialog->hook) {
		const INT_PTR answer = (INT_PTR)dialog->hook(window, message, wparam, lparam);
		if (answer)
			return answer;
	}
	switch (message) {
	case WM_COMMAND:
		return command(window, dialog, LOWORD(wparam), HIWORD(wparam));
	case WM_CTLCOLORSTATIC:
		if (GetDlgCtrlID((HWND)lparam) != stc5)
			return FALSE;
		SetTextColor((HDC)wparam, dialog->color);
		SetBkColor((HDC)wparam, GetSysColor(COLOR_BTNFACE));
		return (INT_PTR)GetSysColorBrush(COLOR_BTNFACE);
	case WM_CHOOSEFONT_GETLOGFONT: {
		/* The Apply button is the hook's to answer, which asks for the font as it stands. */
		LOGFONTW *kept = dialog->request->lpLogFont;
		CHOOSEFONTW asked = *dialog->request;
		read_controls(window, dialog);
		dialog->font.lfHeight = -MulDiv(dialog->tenths, dialog->dpi, 720);
		asked.lpLogFont = lparam ? (LOGFONTW *)lparam : kept;
		asked.Flags &= ~CF_USESTYLE;
		give(dialog, &asked);
		return TRUE;
	}
	case WM_CHOOSEFONT_SETLOGFONT:
		load_font(dialog, (const void *)lparam);
		ask(window, cmb1, CB_SELECTSTRING, (WPARAM)-1, (LPARAM)dialog->font.lfFaceName);
		show_family(window, dialog);
		show_sample(window, dialog);
		return TRUE;
	case WM_CHOOSEFONT_SETFLAGS:
		dialog->request->Flags = (DWORD)lparam;
		return TRUE;
	case WM_DESTROY:
		RemovePropW(window, L"RavenFontDialog");
		return FALSE;
	}
	return FALSE;
}

static void lay_out(Template *made)
{
	const DWORD list = CBS_SIMPLE | CBS_AUTOHSCROLL | CBS_DISABLENOSCROLL | WS_VSCROLL | WS_TABSTOP;
	const DWORD drop = CBS_DROPDOWNLIST | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP;
	template_begin(made, L"Font", 287, 196);
	template_item(made, CLASS_STATIC, L"&Font:", stc1, SS_LEFT, 7, 7, 40, 9);
	template_item(made, CLASS_COMBOBOX, L"", cmb1, list | CBS_SORT, 7, 16, 98, 76);
	template_item(made, CLASS_STATIC, L"Font st&yle:", stc2, SS_LEFT, 110, 7, 44, 9);
	template_item(made, CLASS_COMBOBOX, L"", cmb2, list, 110, 16, 74, 76);
	template_item(made, CLASS_STATIC, L"&Size:", stc3, SS_LEFT, 189, 7, 30, 9);
	template_item(made, CLASS_COMBOBOX, L"", cmb3, list, 190, 16, 36, 76);
	template_item(made, CLASS_BUTTON, L"Effects", grp1, BS_GROUPBOX | WS_GROUP, 7, 97, 98, 72);
	template_item(made, CLASS_BUTTON, L"Stri&keout", chx1, BS_AUTOCHECKBOX | WS_TABSTOP, 13, 110, 60, 10);
	template_item(made, CLASS_BUTTON, L"&Underline", chx2, BS_AUTOCHECKBOX | WS_TABSTOP, 13, 123, 60, 10);
	template_item(made, CLASS_STATIC, L"&Color:", stc4, SS_LEFT, 13, 136, 30, 9);
	template_item(made, CLASS_COMBOBOX, L"", cmb4, drop, 13, 146, 82, 100);
	template_item(made, CLASS_BUTTON, L"Sample", grp2, BS_GROUPBOX | WS_GROUP, 110, 97, 116, 43);
	template_item(made, CLASS_STATIC, L"AaBbYyZz", stc5, SS_CENTER | SS_CENTERIMAGE | SS_NOPREFIX, 116, 107, 104, 29);
	template_item(made, CLASS_STATIC, L"Sc&ript:", stc7, SS_LEFT, 110, 147, 30, 9);
	template_item(made, CLASS_COMBOBOX, L"", cmb5, drop, 110, 157, 116, 80);
	template_item(made, CLASS_BUTTON, L"OK", IDOK, BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP, 231, 16, 45, 14);
	template_item(made, CLASS_BUTTON, L"Cancel", IDCANCEL, BS_PUSHBUTTON | WS_TABSTOP, 231, 32, 45, 14);
	template_item(made, CLASS_BUTTON, L"&Apply", psh3, BS_PUSHBUTTON | WS_TABSTOP, 231, 48, 45, 14);
	template_item(made, CLASS_BUTTON, L"&Help", pshHelp, BS_PUSHBUTTON | WS_TABSTOP, 231, 64, 45, 14);
}

static BOOL choose_font(CHOOSEFONTW *request, BOOL wide)
{
	FontDialog dialog;
	Template made;
	const DLGTEMPLATE *shown = (const DLGTEMPLATE *)made.words;
	if (!request || request->lStructSize != sizeof *request)
		return dialog_failure(CDERR_STRUCTSIZE);
	if (!request->lpLogFont)
		return dialog_failure(CDERR_INITIALIZATION);
	if (request->Flags & CF_ENABLEHOOK && !request->lpfnHook)
		return dialog_failure(CDERR_NOHOOK);
	if (request->Flags & CF_LIMITSIZE && request->nSizeMax < request->nSizeMin)
		return dialog_failure(CFERR_MAXLESSTHANMIN);
	if (request->Flags & (CF_ENABLETEMPLATE | CF_ENABLETEMPLATEHANDLE)) {
		shown = program_template(request->hInstance, request->lpTemplateName, (request->Flags & CF_ENABLETEMPLATE) != 0, wide);
		if (!shown)
			return FALSE;
	} else {
		lay_out(&made);
	}
	ZeroMemory(&dialog, sizeof dialog);
	dialog.request = request;
	dialog.wide = wide;
	dialog.hook = request->Flags & CF_ENABLEHOOK ? (Hook)request->lpfnHook : NULL;
	const HDC screen = GetDC(NULL);
	dialog.dpi = GetDeviceCaps(screen, LOGPIXELSY);
	/* Printer fonts alone are those of the printer the program passes. */
	dialog.dc = request->Flags & CF_PRINTERFONTS && !(request->Flags & CF_SCREENFONTS) && request->hDC ? request->hDC : screen;
	dialog.color = request->Flags & CF_EFFECTS ? request->rgbColors : GetSysColor(COLOR_WINDOWTEXT);
	dialog.tenths = 100;
	dialog.font.lfWeight = FW_NORMAL;
	dialog.font.lfCharSet = DEFAULT_CHARSET;
	if (request->Flags & (CF_INITTOLOGFONTSTRUCT | CF_SELECTSCRIPT))
		load_font(&dialog, request->lpLogFont);
	if (request->Flags & CF_USESTYLE && request->lpszStyle) {
		if (wide)
			lstrcpynW(dialog.style, request->lpszStyle, LF_FACESIZE);
		else
			MultiByteToWideChar(CP_ACP, 0, (const char *)request->lpszStyle, -1, dialog.style, LF_FACESIZE);
	}
	set_dialog_error(0);
	const INT_PTR answer = DialogBoxIndirectParamW(GetModuleHandleW(NULL), shown, request->hwndOwner, font_proc, (LPARAM)&dialog);
	ReleaseDC(NULL, screen);
	if (dialog.sample)
		DeleteObject(dialog.sample);
	return answer == -1 ? dialog_failure(CDERR_DIALOGFAILURE) : answer == IDOK;
}

/* Both forms hold the same fields; the font and the strings differ. */
BOOL WINAPI ChooseFontW(LPCHOOSEFONTW request) { return choose_font(request, TRUE); }
BOOL WINAPI ChooseFontA(LPCHOOSEFONTA request) { return choose_font((CHOOSEFONTW *)request, FALSE); }
