/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The dialogs in which a user chooses a format or a filter. One dialog does both: a list of kinds and, for the kind that is chosen, a list of what the drivers
 * have of it. The numbers of its controls are those a program's own template and hook know. */
#include "manager.h"
#include <msacmdlg.h>

enum { TEXT_KIND = 200, TEXT_CHOICE, WIDTH = 230, HEIGHT = 92 };

/* An entry of the second list: a WAVEFORMATEX or a WAVEFILTER, whose size comes first. */
typedef struct { DWORD size; BYTE bytes[]; } entry;

typedef struct {
	BOOL filters, narrow;
	/* What the program gave, in either width: the two begin alike and the texts are read before. */
	void *about;
	DWORD style, enumeration, room;
	BYTE *chosen;
	const void *like;
	const WCHAR *title;
	UINT(CALLBACK *hook)(HWND, UINT, WPARAM, LPARAM);
	WCHAR kind[ACMFORMATTAGDETAILS_FORMATTAG_CHARS], choice[ACMFORMATDETAILS_FORMAT_CHARS];
	DWORD tag;
	MMRESULT result;
} dialog;

static DWORD tag_of(const dialog *self, const void *what) { return self->filters ? ((const WAVEFILTER *)what)->dwFilterTag : ((const WAVEFORMATEX *)what)->wFormatTag; }

/* ---- a template of our own ---- */

static WORD *aligned(WORD *at) { return (WORD *)(((ULONG_PTR)at + 3) & ~(ULONG_PTR)3); }

static WORD *text(WORD *at, const WCHAR *what)
{
	const int count = lstrlenW(what) + 1;
	memcpy(at, what, count * sizeof(WCHAR));
	return at + count;
}

static WORD *control(WORD *at, WORD kind, DWORD style, int x, int y, int width, int height, WORD id, const WCHAR *label)
{
	DLGITEMTEMPLATE *const item = (DLGITEMTEMPLATE *)aligned(at);
	item->style = WS_CHILD | WS_VISIBLE | style, item->dwExtendedStyle = 0;
	item->x = (short)x, item->y = (short)y, item->cx = (short)width, item->cy = (short)height, item->id = id;
	at = (WORD *)(item + 1);
	*at++ = 0xffff, *at++ = kind;
	at = text(at, label);
	*at++ = 0;
	return at;
}

static const DLGTEMPLATE *own_template(const dialog *self, WORD *room)
{
	enum { BUTTON = 0x80, STATIC = 0x82, COMBO = 0x85 };
	const DWORD lists = CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP;
	const BOOL help = (self->style & ACMFORMATCHOOSE_STYLEF_SHOWHELP) != 0;
	DLGTEMPLATE *const made = (DLGTEMPLATE *)room;
	made->style = DS_MODALFRAME | DS_SETFONT | DS_3DLOOK | WS_POPUP | WS_CAPTION | WS_SYSMENU | (self->style & ACMFORMATCHOOSE_STYLEF_CONTEXTHELP ? DS_CONTEXTHELP : 0);
	made->dwExtendedStyle = 0, made->cdit = help ? 7 : 6, made->x = made->y = 20, made->cx = WIDTH, made->cy = HEIGHT;
	WORD *at = (WORD *)(made + 1);
	*at++ = 0, *at++ = 0;
	at = text(at, self->title ? self->title : self->filters ? L"Filter Selection" : L"Sound Selection");
	*at++ = 8;
	at = text(at, L"MS Shell Dlg");
	at = control(at, STATIC, SS_LEFT, 6, 10, 46, 9, TEXT_KIND, self->filters ? L"&Filter:" : L"&Format:");
	at = control(at, COMBO, lists | CBS_SORT, 54, 8, WIDTH - 60, 90, IDD_ACMFORMATCHOOSE_CMB_FORMATTAG, L"");
	at = control(at, STATIC, SS_LEFT, 6, 30, 46, 9, TEXT_CHOICE, L"&Attributes:");
	at = control(at, COMBO, lists, 54, 28, WIDTH - 60, 110, IDD_ACMFORMATCHOOSE_CMB_FORMAT, L"");
	at = control(at, BUTTON, BS_DEFPUSHBUTTON | WS_TABSTOP, WIDTH - (help ? 162 : 108), HEIGHT - 22, 50, 14, IDOK, L"OK");
	at = control(at, BUTTON, BS_PUSHBUTTON | WS_TABSTOP, WIDTH - (help ? 108 : 54), HEIGHT - 22, 50, 14, IDCANCEL, L"Cancel");
	if (help)
		control(at, BUTTON, BS_PUSHBUTTON | WS_TABSTOP, WIDTH - 54, HEIGHT - 22, 50, 14, IDD_ACMFORMATCHOOSE_BTN_HELP, L"&Help");
	return made;
}

/* ---- what is in the lists ---- */

/* A hook that answers anything but nothing keeps an entry out. */
static BOOL kept_out(HWND window, const dialog *self, WPARAM what, void *about)
{
	return self->hook && self->hook(window, MM_ACM_FORMATCHOOSE, what, (LPARAM)about) == TRUE;
}

typedef struct { HWND window; dialog *self; } filling;

static void add_kind(const filling *to, const WCHAR *name, DWORD tag, BOOL chosen)
{
	const HWND kinds = GetDlgItem(to->window, IDD_ACMFORMATCHOOSE_CMB_FORMATTAG);
	if (SendMessageW(kinds, CB_FINDSTRINGEXACT, -1, (LPARAM)name) != CB_ERR)
		return;
	const int at = (int)SendMessageW(kinds, CB_ADDSTRING, 0, (LPARAM)name);
	SendMessageW(kinds, CB_SETITEMDATA, at, tag);
	if (chosen)
		SendMessageW(kinds, CB_SETCURSEL, at, 0);
}

static BOOL CALLBACK one_format_tag(HACMDRIVERID id, ACMFORMATTAGDETAILSW *about, DWORD_PTR context, DWORD support)
{
	const filling *const to = (const filling *)context;
	(void)id, (void)support;
	if (!kept_out(to->window, to->self, FORMATCHOOSE_FORMATTAG_VERIFY, about))
		add_kind(to, about->szFormatTag, about->dwFormatTag, about->dwFormatTag == to->self->tag);
	return TRUE;
}

static BOOL CALLBACK one_filter_tag(HACMDRIVERID id, ACMFILTERTAGDETAILSW *about, DWORD_PTR context, DWORD support)
{
	const filling *const to = (const filling *)context;
	(void)id, (void)support;
	if (!kept_out(to->window, to->self, FILTERCHOOSE_FILTERTAG_VERIFY, about))
		add_kind(to, about->szFilterTag, about->dwFilterTag, about->dwFilterTag == to->self->tag);
	return TRUE;
}

static void add_choice(const filling *to, const WCHAR *name, const void *what, DWORD size)
{
	const HWND choices = GetDlgItem(to->window, IDD_ACMFORMATCHOOSE_CMB_FORMAT);
	WCHAR line[ACMFORMATDETAILS_FORMAT_CHARS + 24];
	entry *const made = ALLOC(sizeof *made + size);
	if (!made)
		return;
	made->size = size;
	memcpy(made->bytes, what, size);
	if (to->self->filters)
		lstrcpynW(line, name, ARRAYSIZE(line));
	else
		wsprintfW(line, L"%-32s%d kb/s", name, (int)(((const WAVEFORMATEX *)what)->nAvgBytesPerSec * 8ull / 1000));
	const int at = (int)SendMessageW(choices, CB_ADDSTRING, 0, (LPARAM)line);
	SendMessageW(choices, CB_SETITEMDATA, at, (LPARAM)made);
	if (to->self->style & ACMFORMATCHOOSE_STYLEF_INITTOWFXSTRUCT && size <= to->self->room && !memcmp(made->bytes, to->self->chosen, size))
		SendMessageW(choices, CB_SETCURSEL, at, 0);
}

static BOOL CALLBACK one_format(HACMDRIVERID id, ACMFORMATDETAILSW *about, DWORD_PTR context, DWORD support)
{
	const filling *const to = (const filling *)context;
	(void)id, (void)support;
	if (about->dwFormatTag == to->self->tag && !kept_out(to->window, to->self, FORMATCHOOSE_FORMAT_VERIFY, about))
		add_choice(to, about->szFormat, about->pwfx, format_size(about->pwfx));
	return TRUE;
}

static BOOL CALLBACK one_filter(HACMDRIVERID id, ACMFILTERDETAILSW *about, DWORD_PTR context, DWORD support)
{
	const filling *const to = (const filling *)context;
	(void)id, (void)support;
	if (!kept_out(to->window, to->self, FILTERCHOOSE_FILTER_VERIFY, about))
		add_choice(to, about->szFilter, about->pwfltr, about->pwfltr->cbStruct);
	return TRUE;
}

static void empty_choices(HWND window)
{
	const HWND choices = GetDlgItem(window, IDD_ACMFORMATCHOOSE_CMB_FORMAT);
	const int count = (int)SendMessageW(choices, CB_GETCOUNT, 0, 0);
	for (int at = 0; at < count; ++at)
		FREE((void *)SendMessageW(choices, CB_GETITEMDATA, at, 0));
	SendMessageW(choices, CB_RESETCONTENT, 0, 0);
}

static void fill_choices(HWND window, dialog *self)
{
	const HWND kinds = GetDlgItem(window, IDD_ACMFORMATCHOOSE_CMB_FORMATTAG), choices = GetDlgItem(window, IDD_ACMFORMATCHOOSE_CMB_FORMAT);
	const int at = (int)SendMessageW(kinds, CB_GETCURSEL, 0, 0);
	const filling to = {window, self};
	empty_choices(window);
	if (at < 0)
		return;
	self->tag = (DWORD)SendMessageW(kinds, CB_GETITEMDATA, at, 0);
	SendMessageW(choices, WM_SETREDRAW, FALSE, 0);
	if (self->filters) {
		DWORD size = 0;
		acmMetrics(NULL, ACM_METRIC_MAX_SIZE_FILTER, &size);
		WAVEFILTER *const room = ALLOC(max(size, sizeof *room));
		if (room) {
			ACMFILTERDETAILSW about = {.cbStruct = sizeof about, .pwfltr = room, .cbwfltr = max(size, sizeof *room)};
			room->cbStruct = sizeof *room, room->dwFilterTag = self->tag;
			acmFilterEnumW(NULL, &about, one_filter, (DWORD_PTR)&to, ACM_FILTERENUMF_DWFILTERTAG);
			FREE(room);
		}
	} else {
		DWORD size = 0;
		acmMetrics(NULL, ACM_METRIC_MAX_SIZE_FORMAT, &size);
		size = max(size, self->like ? format_size(self->like) : 0);
		WAVEFORMATEX *const room = ALLOC(size + sizeof *room);
		if (room) {
			ACMFORMATDETAILSW about = {.cbStruct = sizeof about, .dwFormatTag = self->tag, .pwfx = room, .cbwfx = size + sizeof *room};
			if (self->like)
				memcpy(room, self->like, format_size(self->like));
			DWORD how = self->enumeration;
			/* The kind chosen narrows the list by itself; a program's own format is still what the rest compares with. */
			if (!(how & (ACM_FORMATENUMF_CONVERT | ACM_FORMATENUMF_SUGGEST)))
				room->wFormatTag = (WORD)self->tag, how |= ACM_FORMATENUMF_WFORMATTAG;
			acmFormatEnumW(NULL, &about, one_format, (DWORD_PTR)&to, how);
			FREE(room);
		}
	}
	SendMessageW(choices, WM_SETREDRAW, TRUE, 0);
	if (SendMessageW(choices, CB_GETCURSEL, 0, 0) == CB_ERR)
		SendMessageW(choices, CB_SETCURSEL, 0, 0);
	EnableWindow(GetDlgItem(window, IDOK), SendMessageW(choices, CB_GETCOUNT, 0, 0) > 0);
	InvalidateRect(choices, NULL, TRUE);
}

static void fill_kinds(HWND window, dialog *self)
{
	const HWND kinds = GetDlgItem(window, IDD_ACMFORMATCHOOSE_CMB_FORMATTAG);
	const filling to = {window, self};
	if (self->filters) {
		ACMFILTERTAGDETAILSW about = {.cbStruct = sizeof about};
		acmFilterTagEnumW(NULL, &about, one_filter_tag, (DWORD_PTR)&to, 0);
	} else if (self->enumeration & ACM_FORMATENUMF_WFORMATTAG && self->like) {
		ACMFORMATTAGDETAILSW about = {.cbStruct = sizeof about, .dwFormatTag = tag_of(self, self->like)};
		if (!acmFormatTagDetailsW(NULL, &about, ACM_FORMATTAGDETAILSF_FORMATTAG))
			one_format_tag(NULL, &about, (DWORD_PTR)&to, 0);
	} else {
		ACMFORMATTAGDETAILSW about = {.cbStruct = sizeof about};
		acmFormatTagEnumW(NULL, &about, one_format_tag, (DWORD_PTR)&to, 0);
	}
	if (SendMessageW(kinds, CB_GETCURSEL, 0, 0) == CB_ERR)
		SendMessageW(kinds, CB_SETCURSEL, 0, 0);
	fill_choices(window, self);
}

/* ---- the dialog ---- */

static void take_choice(HWND window, dialog *self)
{
	const HWND kinds = GetDlgItem(window, IDD_ACMFORMATCHOOSE_CMB_FORMATTAG), choices = GetDlgItem(window, IDD_ACMFORMATCHOOSE_CMB_FORMAT);
	const int at = (int)SendMessageW(choices, CB_GETCURSEL, 0, 0);
	const entry *const what = at < 0 ? NULL : (const entry *)SendMessageW(choices, CB_GETITEMDATA, at, 0);
	if (!what)
		return;
	WCHAR name[ACMFORMATDETAILS_FORMAT_CHARS + 24];
	SendMessageW(kinds, CB_GETLBTEXT, SendMessageW(kinds, CB_GETCURSEL, 0, 0), (LPARAM)self->kind);
	SendMessageW(choices, CB_GETLBTEXT, at, (LPARAM)name);
	lstrcpynW(self->choice, name, ARRAYSIZE(self->choice));
	if (what->size > self->room)
		self->result = ACMERR_NOTPOSSIBLE;
	else {
		memset(self->chosen, 0, self->room);
		memcpy(self->chosen, what->bytes, what->size);
		self->result = MMSYSERR_NOERROR;
	}
	EndDialog(window, TRUE);
}

static INT_PTR CALLBACK on_message(HWND window, UINT message, WPARAM first, LPARAM second)
{
	dialog *self = (dialog *)GetWindowLongPtrW(window, DWLP_USER);
	if (message == WM_INITDIALOG) {
		self = (dialog *)second;
		SetWindowLongPtrW(window, DWLP_USER, second);
		if (self->title)
			SetWindowTextW(window, self->title);
		fill_kinds(window, self);
		return self->hook ? (INT_PTR)self->hook(window, message, first, (LPARAM)self->about) : TRUE;
	}
	if (!self)
		return FALSE;
	if (self->hook) {
		const UINT answer = self->hook(window, message, first, second);
		if (answer)
			return answer;
	}
	if (message == WM_DESTROY)
		empty_choices(window);
	if (message != WM_COMMAND)
		return FALSE;
	switch (LOWORD(first)) {
	case IDD_ACMFORMATCHOOSE_CMB_FORMATTAG:
		if (HIWORD(first) == CBN_SELCHANGE)
			fill_choices(window, self);
		return TRUE;
	case IDOK:
		take_choice(window, self);
		return TRUE;
	case IDCANCEL:
		self->result = ACMERR_CANCELED;
		EndDialog(window, FALSE);
		return TRUE;
	case IDD_ACMFORMATCHOOSE_BTN_HELP: {
		const HWND owner = GetParent(window);
		if (owner)
			PostMessageW(owner, RegisterWindowMessageW(ACMHELPMSGSTRINGW), (WPARAM)window, 0);
		return TRUE;
	}
	}
	return FALSE;
}

static MMRESULT run(dialog *self, HWND owner, HINSTANCE module, const void *template_name)
{
	WORD room[1024] __attribute__((aligned(4)));
	INT_PTR ended;
	self->result = MMSYSERR_ERROR;
	if (self->style & ACMFORMATCHOOSE_STYLEF_INITTOWFXSTRUCT)
		self->tag = tag_of(self, self->chosen);
	else
		self->tag = self->filters ? 0 : WAVE_FORMAT_PCM;
	if (self->style & ACMFORMATCHOOSE_STYLEF_ENABLETEMPLATEHANDLE)
		ended = DialogBoxIndirectParamW(module, (const DLGTEMPLATE *)LockResource((HGLOBAL)module), owner, on_message, (LPARAM)self);
	else if (self->style & ACMFORMATCHOOSE_STYLEF_ENABLETEMPLATE)
		ended = self->narrow ? DialogBoxParamA(module, template_name, owner, on_message, (LPARAM)self) : DialogBoxParamW(module, template_name, owner, on_message, (LPARAM)self);
	else
		ended = DialogBoxIndirectParamW(GetModuleHandleW(NULL), own_template(self, room), owner, on_message, (LPARAM)self);
	return ended == -1 ? MMSYSERR_ERROR : self->result;
}

/* The four functions differ in the kind of the choice and of the texts; their structures have the same fields under other names. */
#define KNOWN_STYLES (ACMFORMATCHOOSE_STYLEF_SHOWHELP | ACMFORMATCHOOSE_STYLEF_ENABLEHOOK | ACMFORMATCHOOSE_STYLEF_ENABLETEMPLATE | ACMFORMATCHOOSE_STYLEF_ENABLETEMPLATEHANDLE | \
	ACMFORMATCHOOSE_STYLEF_INITTOWFXSTRUCT | ACMFORMATCHOOSE_STYLEF_CONTEXTHELP)

#define DEFINE_CHOOSE(name, type, of_filters, in_code_page, what, room_field, like_field, kind_field, choice_field, put, title_from) \
EXPORT MMRESULT WINAPI name(type *about) \
{ \
	if (!about || about->cbStruct < sizeof *about || !about->what || about->room_field < (of_filters ? sizeof(WAVEFILTER) : sizeof(PCMWAVEFORMAT))) \
		return MMSYSERR_INVALPARAM; \
	if (about->fdwStyle & ~KNOWN_STYLES) \
		return MMSYSERR_INVALFLAG; \
	if (about->fdwStyle & ACMFORMATCHOOSE_STYLEF_ENABLEHOOK && !about->pfnHook) \
		return MMSYSERR_INVALPARAM; \
	WCHAR title[256]; \
	dialog self = {.filters = of_filters, .narrow = in_code_page, .about = about, .style = about->fdwStyle, .enumeration = about->fdwEnum, .room = about->room_field, .chosen = (BYTE *)about->what, \
		.like = about->like_field, .hook = about->fdwStyle & ACMFORMATCHOOSE_STYLEF_ENABLEHOOK ? (void *)about->pfnHook : NULL}; \
	self.title = title_from(about->pszTitle, title); \
	const MMRESULT result = run(&self, about->hwndOwner, about->hInstance, about->pszTemplateName); \
	if (!result) { \
		put(about->kind_field, ARRAYSIZE(about->kind_field), self.kind); \
		put(about->choice_field, ARRAYSIZE(about->choice_field), self.choice); \
		if (about->pszName && about->cchName) \
			about->pszName[0] = 0; \
	} \
	return result; \
}

static void put_narrow(char *out, int count, const WCHAR *text)
{
	if (!WideCharToMultiByte(CP_ACP, 0, text, -1, out, count, NULL, NULL))
		out[count - 1] = 0;
}

static void put_wide(WCHAR *out, int count, const WCHAR *text) { lstrcpynW(out, text, count); }
static const WCHAR *title_of(const WCHAR *given, WCHAR *room) { return (void)room, given; }
static const WCHAR *title_narrow(const char *given, WCHAR *room) { return given && MultiByteToWideChar(CP_ACP, 0, given, -1, room, 256) ? room : NULL; }

DEFINE_CHOOSE(acmFormatChooseW, ACMFORMATCHOOSEW, FALSE, FALSE, pwfx, cbwfx, pwfxEnum, szFormatTag, szFormat, put_wide, title_of)
DEFINE_CHOOSE(acmFormatChooseA, ACMFORMATCHOOSEA, FALSE, TRUE, pwfx, cbwfx, pwfxEnum, szFormatTag, szFormat, put_narrow, title_narrow)
DEFINE_CHOOSE(acmFilterChooseW, ACMFILTERCHOOSEW, TRUE, FALSE, pwfltr, cbwfltr, pwfltrEnum, szFilterTag, szFilter, put_wide, title_of)
DEFINE_CHOOSE(acmFilterChooseA, ACMFILTERCHOOSEA, TRUE, TRUE, pwfltr, cbwfltr, pwfltrEnum, szFilterTag, szFilter, put_narrow, title_narrow)
