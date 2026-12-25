/* SPDX-License-Identifier: MIT */
#include "vf.h"
#include <commctrl.h>
#include <commdlg.h>
#include <digitalv.h>

/* The MCI window: a device of the Media Control Interface with a window around it, which has a bar of controls, sizes itself after the film and tells its
 * owner what goes on. The file dialogs of the preview family show no preview. */

static const WCHAR class_name[] = L"MCIWndClass";
static DWORD creating_wide;
static LONG last_alias = 1000;

enum
{
	BAR_HEIGHT = 26,
	BUTTON_WIDTH = 24,
	/* As narrow as a window with a bar makes itself. */
	LEAST_WIDTH = 120,
	BAR_ID = 747,
	COMMAND_PLAY = 1,
	COMMAND_MENU,
	COMMAND_RECORD,
	COMMAND_OPEN,
	COMMAND_CLOSE,
	COMMAND_CONFIGURE,
	COMMAND_HALF,
	COMMAND_SAME,
	COMMAND_TWICE,
	ACTIVE_PERIOD = 500,
	INACTIVE_PERIOD = 2000,
	TIMER = 1,
};

typedef struct
{
	HWND window, owner, slider, buttons;
	/* The lower half of its styles, without the wish to show a name where the frame has no room for one. */
	DWORD styles;
	HBITMAP pictures;
	MCIDEVICEID device;
	/* The number that is the device's name in commands of words. */
	UINT alias;
	LRESULT error;
	/* What the device can do, which stays as it was when it closes. */
	BOOL plays, shows, records, saves, ejects, configures;
	BOOL repeats, dragging;
	/* The size of the picture at a zoom of 100. */
	SIZE natural;
	UINT zoom, active, inactive;
	DWORD told_mode, told_position;
	WCHAR name[MAX_PATH];
	/* What the last command sent as words answered. */
	WCHAR answer[256];
} mci_view;

static DWORD styles_of(const mci_view *view) { return view->styles; }

static void tell(const mci_view *view, DWORD style, UINT message, LPARAM what)
{
	if (view->owner && styles_of(view) & style)
		SendMessageW(view->owner, message, (WPARAM)view->window, what);
}

static void tell_media(const mci_view *view)
{
	char narrow[MAX_PATH] = "";
	WideCharToMultiByte(CP_ACP, 0, view->name, -1, narrow, sizeof(narrow), NULL, NULL);
	tell(view, MCIWNDF_NOTIFYMEDIAW, MCIWNDM_NOTIFYMEDIA, styles_of(view) & MCIWNDF_NOTIFYANSI ? (LPARAM)narrow : (LPARAM)view->name);
}

/* What a command came to: an error is told and, unless the window is not to, shown. */
static LRESULT outcome(mci_view *view, MCIERROR error)
{
	WCHAR text[200];
	view->error = error;
	if (!error)
		return 0;
	tell(view, MCIWNDF_NOTIFYERROR, MCIWNDM_NOTIFYERROR, error);
	if (!(styles_of(view) & MCIWNDF_NOERRORDLG) && mciGetErrorStringW(error, text, ARRAYSIZE(text)))
		MessageBoxW(view->window, text, L"MCI", MB_OK | MB_ICONEXCLAMATION);
	return error;
}

static MCIERROR send(const mci_view *view, UINT message, DWORD_PTR flags, void *params)
{
	return view->device ? mciSendCommandW(view->device, message, flags, (DWORD_PTR)params) : 0;
}

static DWORD status(const mci_view *view, DWORD item, DWORD_PTR flags, DWORD other)
{
	MCI_STATUS_PARMS params = {0, 0, item, 0};
	return view->device && !send(view, MCI_STATUS, MCI_STATUS_ITEM | flags, &params) ? (DWORD)params.dwReturn : other;
}

static BOOL able(const mci_view *view, DWORD item)
{
	MCI_GETDEVCAPS_PARMS params = {0, 0, item};
	return view->device && !send(view, MCI_GETDEVCAPS, MCI_GETDEVCAPS_ITEM, &params) && params.dwReturn;
}

static DWORD mode_of(const mci_view *view) { return status(view, MCI_STATUS_MODE, 0, MCI_MODE_NOT_READY); }
static DWORD position_of(const mci_view *view) { return status(view, MCI_STATUS_POSITION, 0, 0); }
static DWORD start_of(const mci_view *view) { return status(view, MCI_STATUS_POSITION, MCI_STATUS_START, 0); }

/* A command in words, with the device's name put behind its first one. */
static MCIERROR say(const mci_view *view, const WCHAR *command, WCHAR *answer, UINT count)
{
	WCHAR text[512];
	int length = 0;
	if (count)
		*answer = 0;
	if (!view->device)
		return 0;
	while (command[length] && command[length] != L' ' && length < 200)
		length++;
	if (lstrlenW(command) > 400)
		return MCIERR_UNRECOGNIZED_COMMAND;
	lstrcpynW(text, command, length + 1);
	wsprintfW(text + length, L" %u%s", view->alias, command + length);
	return mciSendStringW(text, answer, count, view->window);
}

/* ---- size ---- */

static int bar_height(const mci_view *view) { return view->buttons ? BAR_HEIGHT : 0; }

static LRESULT put(mci_view *view, DWORD which, const RECT *place)
{
	MCI_DGV_PUT_PARMS params = {0};
	if (!place)
		return outcome(view, MCIERR_NULL_PARAMETER_BLOCK);
	params.rc = *place;
	params.rc.right -= params.rc.left;
	params.rc.bottom -= params.rc.top;
	return outcome(view, send(view, MCI_PUT, MCI_DGV_RECT | which, &params));
}

static LRESULT where(const mci_view *view, DWORD which, RECT *place)
{
	MCI_DGV_WHERE_PARMS params = {0};
	MCIERROR result;
	if (!place)
		return MCIERR_NULL_PARAMETER_BLOCK;
	SetRectEmpty(place);
	if (!view->shows || !view->device)
		return 0;
	if (!(result = send(view, MCI_WHERE, which, &params)))
		SetRect(place, params.rc.left, params.rc.top, params.rc.left + params.rc.right, params.rc.top + params.rc.bottom);
	return result;
}

/* The bar at the bottom, and the picture over the rest. */
static void arrange(mci_view *view)
{
	RECT inner, place;
	GetClientRect(view->window, &inner);
	const int top = inner.bottom - bar_height(view);
	if (view->buttons)
	{
		SetWindowPos(view->buttons, NULL, 0, top, inner.right, BAR_HEIGHT, SWP_NOZORDER | SWP_NOACTIVATE);
		const int left = (int)SendMessageW(view->buttons, TB_BUTTONCOUNT, 0, 0) * BUTTON_WIDTH;
		SetWindowPos(view->slider, NULL, left, top + 2, max(inner.right - left, 0), BAR_HEIGHT, SWP_NOZORDER | SWP_NOACTIVATE);
	}
	if (view->shows && view->device && !(styles_of(view) & MCIWNDF_NOAUTOSIZEMOVIE) && top > 0 && inner.right > 0)
	{
		MCI_DGV_PUT_PARMS params = {0};
		SetRect(&place, 0, 0, inner.right, top);
		params.rc = place;
		send(view, MCI_PUT, MCI_DGV_RECT | MCI_DGV_PUT_DESTINATION, &params);
	}
	InvalidateRect(view->window, NULL, TRUE);
}

/* The window as large as its picture at the zoom it has. */
static void fit(mci_view *view)
{
	RECT place = {0, 0, 0, 0};
	if (view->shows && view->device)
	{
		place.right = MulDiv(view->natural.cx, view->zoom, 100);
		place.bottom = MulDiv(view->natural.cy, view->zoom, 100);
		if (styles_of(view) & MCIWNDF_NOAUTOSIZEMOVIE)
			put(view, MCI_DGV_PUT_DESTINATION, &place);
	}
	else
	{
		GetClientRect(view->window, &place);
		place.bottom = 0;
	}
	if (styles_of(view) & MCIWNDF_NOAUTOSIZEWINDOW)
	{
		arrange(view);
		return;
	}
	place.bottom += bar_height(view);
	AdjustWindowRectEx(&place, GetWindowLongW(view->window, GWL_STYLE), FALSE, GetWindowLongW(view->window, GWL_EXSTYLE));
	SetWindowPos(view->window, NULL, 0, 0, place.right - place.left, place.bottom - place.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* ---- the bar ---- */

static void draw_picture(HDC dc, int index, COLORREF colour)
{
	const int left = index * 16;
	const POINT play[] = {{left + 5, 3}, {left + 5, 12}, {left + 10, 8}}, menu[] = {{left + 4, 6}, {left + 11, 6}, {left + 7, 10}};
	const HGDIOBJ brush = SelectObject(dc, GetStockObject(DC_BRUSH)), pen = SelectObject(dc, GetStockObject(DC_PEN));
	SetDCBrushColor(dc, colour);
	SetDCPenColor(dc, colour);
	switch (index)
	{
	case 0: Polygon(dc, play, ARRAYSIZE(play)); break;
	case 1: Rectangle(dc, left + 4, 4, left + 12, 12); break;
	case 2: Polygon(dc, menu, ARRAYSIZE(menu)); break;
	default:
		SetDCBrushColor(dc, RGB(192, 0, 0));
		SetDCPenColor(dc, RGB(192, 0, 0));
		Ellipse(dc, left + 4, 4, left + 12, 12);
		break;
	}
	SelectObject(dc, brush);
	SelectObject(dc, pen);
}

static HBITMAP make_pictures(HWND window)
{
	const HDC screen = GetDC(window), dc = CreateCompatibleDC(screen);
	const HBITMAP pictures = CreateCompatibleBitmap(screen, 64, 16);
	const HGDIOBJ old = SelectObject(dc, pictures);
	const RECT whole = {0, 0, 64, 16};
	FillRect(dc, &whole, GetSysColorBrush(COLOR_BTNFACE));
	for (int index = 0; index < 4; ++index)
		draw_picture(dc, index, GetSysColor(COLOR_BTNTEXT));
	SelectObject(dc, old);
	DeleteDC(dc);
	ReleaseDC(window, screen);
	return pictures;
}

static void add_button(const mci_view *view, int picture, int command)
{
	TBBUTTON button;
	memset(&button, 0, sizeof(button));
	button.iBitmap = picture;
	button.idCommand = command;
	button.fsState = TBSTATE_ENABLED;
	SendMessageW(view->buttons, TB_ADDBUTTONSW, 1, (LPARAM)&button);
}

/* comctl32 is loaded when a window has a bar, so that programs that only draw films do without it. */
static BOOL load_controls(void)
{
	const HMODULE library = LoadLibraryW(L"comctl32.dll");
	BOOL (WINAPI *begin)(const INITCOMMONCONTROLSEX *) = library ? (void *)GetProcAddress(library, "InitCommonControlsEx") : NULL;
	const INITCOMMONCONTROLSEX classes = {sizeof(classes), ICC_BAR_CLASSES};
	return begin && begin(&classes);
}

static void show_bar(mci_view *view)
{
	const DWORD style = WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
	const HINSTANCE module = (HINSTANCE)GetWindowLongPtrW(view->window, GWLP_HINSTANCE);
	TBADDBITMAP pictures;
	if (styles_of(view) & MCIWNDF_NOPLAYBAR)
	{
		if (view->buttons)
		{
			DestroyWindow(view->slider);
			DestroyWindow(view->buttons);
			DeleteObject(view->pictures);
			view->slider = view->buttons = NULL;
			view->pictures = NULL;
		}
		return;
	}
	if (!view->buttons)
	{
		if (!load_controls())
			return;
		view->buttons = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, style | TBSTYLE_TOOLTIPS | CCS_NOPARENTALIGN | CCS_NORESIZE | CCS_TOP, 0, 0, 0, 0, view->window, (HMENU)BAR_ID, module, NULL);
		if (!view->buttons)
			return;
		view->pictures = make_pictures(view->window);
		SendMessageW(view->buttons, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
		SendMessageW(view->buttons, TB_SETBITMAPSIZE, 0, MAKELPARAM(16, 16));
		SendMessageW(view->buttons, TB_SETBUTTONSIZE, 0, MAKELPARAM(BUTTON_WIDTH, 22));
		pictures.hInst = NULL;
		pictures.nID = (UINT_PTR)view->pictures;
		SendMessageW(view->buttons, TB_ADDBITMAP, 4, (LPARAM)&pictures);
		view->slider = CreateWindowExW(0, TRACKBAR_CLASSW, NULL, style, 0, 0, 0, 0, view->window, NULL, module, NULL);
		SetWindowPos(view->slider, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
	}
	while (SendMessageW(view->buttons, TB_DELETEBUTTON, 0, 0))
		;
	add_button(view, 0, COMMAND_PLAY);
	if (!(styles_of(view) & MCIWNDF_NOMENU))
		add_button(view, 2, COMMAND_MENU);
	if (styles_of(view) & MCIWNDF_RECORD)
		add_button(view, 3, COMMAND_RECORD);
}

static void set_range(const mci_view *view)
{
	const DWORD first = start_of(view);
	if (!view->slider)
		return;
	SendMessageW(view->slider, TBM_SETRANGEMIN, FALSE, first);
	SendMessageW(view->slider, TBM_SETRANGEMAX, TRUE, first + status(view, MCI_STATUS_LENGTH, 0, 0));
	SendMessageW(view->slider, TBM_SETPOS, TRUE, position_of(view));
}

/* The name of the file, the position and what the device does, whichever the window is to show. */
static void set_title(const mci_view *view)
{
	const DWORD style = styles_of(view);
	WCHAR title[MAX_PATH + 100], position[60] = L"", mode[60] = L"";
	const WCHAR *name = view->name;
	if (!(style & MCIWNDF_SHOWALL))
		return;
	if (!view->device)
	{
		SetWindowTextW(view->window, L"No Device");
		return;
	}
	for (const WCHAR *at = name; *at; ++at)
		if (*at == L'\\' || *at == L'/')
			name = at + 1;
	if (style & MCIWNDF_SHOWPOS)
		say(view, L"status position", position, ARRAYSIZE(position));
	if (style & MCIWNDF_SHOWMODE)
		say(view, L"status mode", mode, ARRAYSIZE(mode));
	lstrcpynW(title, style & MCIWNDF_SHOWNAME ? name : L"", MAX_PATH);
	if (style & (MCIWNDF_SHOWPOS | MCIWNDF_SHOWMODE))
		wsprintfW(title + lstrlenW(title), L" (%s%s%s)", position, *position && *mode ? L" - " : L"", mode);
	SetWindowTextW(view->window, title);
}

/* What has changed since the last look: told, and shown on the bar and in the title. */
static void look(mci_view *view)
{
	const DWORD mode = mode_of(view), position = position_of(view);
	const BOOL moved = position != view->told_position, changed = mode != view->told_mode;
	view->told_mode = mode;
	view->told_position = position;
	if (changed)
	{
		SetTimer(view->window, TIMER, mode == MCI_MODE_PLAY || mode == MCI_MODE_RECORD || mode == MCI_MODE_SEEK ? view->active : view->inactive, NULL);
		if (view->buttons)
			SendMessageW(view->buttons, TB_CHANGEBITMAP, COMMAND_PLAY, mode == MCI_MODE_PLAY);
		tell(view, MCIWNDF_NOTIFYMODE, MCIWNDM_NOTIFYMODE, mode);
	}
	if (moved)
	{
		if (view->slider && !view->dragging)
			SendMessageW(view->slider, TBM_SETPOS, TRUE, position);
		tell(view, MCIWNDF_NOTIFYPOS, MCIWNDM_NOTIFYPOS, position);
	}
	if (moved || changed)
		set_title(view);
}

/* ---- the device ---- */

static void close_device(mci_view *view)
{
	const MCIDEVICEID device = view->device;
	view->device = 0;
	view->name[0] = 0;
	if (device)
		mciSendCommandW(device, MCI_CLOSE, 0, 0);
}

/* The film in this window, with its size for the one it has at a zoom of 100. */
static void take_picture(mci_view *view)
{
	MCI_DGV_WINDOW_PARMSW params = {0};
	RECT source;
	params.hWnd = view->window;
	view->shows = able(view, MCI_GETDEVCAPS_HAS_VIDEO) && !send(view, MCI_WINDOW, MCI_DGV_WINDOW_HWND, &params);
	if (view->shows && !where(view, MCI_DGV_WHERE_SOURCE, &source))
	{
		view->natural.cx = source.right - source.left;
		view->natural.cy = source.bottom - source.top;
		if (view->buttons)
			view->natural.cx = max(view->natural.cx, LEAST_WIDTH);
	}
}

/* Opens a file, or a new one of a type, in the place of what the window has. */
static LRESULT open_device(mci_view *view, const WCHAR *name, BOOL fresh)
{
	MCI_OPEN_PARMSW params = {0};
	WCHAR alias[20];
	const HCURSOR before = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
	const UINT number = InterlockedIncrement(&last_alias);
	wsprintfW(alias, L"%u", number);
	params.lpstrAlias = alias;
	params.lpstrDeviceType = fresh ? (name ? name : L"waveaudio") : NULL;
	params.lpstrElementName = fresh ? L"" : name;
	const MCIERROR error = !name && !fresh ? MCIERR_NULL_PARAMETER_BLOCK : mciSendCommandW(0, MCI_OPEN, MCI_WAIT | MCI_OPEN_ALIAS | MCI_OPEN_ELEMENT | (fresh ? MCI_OPEN_TYPE : 0), (DWORD_PTR)&params);
	SetCursor(before);
	if (error)
		return outcome(view, error);
	close_device(view);
	view->device = params.wDeviceID;
	lstrcpynW(view->name, fresh ? params.lpstrDeviceType : name, ARRAYSIZE(view->name));
	view->alias = number;
	return 0;
}

static LRESULT open_named(mci_view *view, const WCHAR *name, BOOL fresh)
{
	const LRESULT error = open_device(view, name, fresh);
	if (error)
		return error;
	view->plays = able(view, MCI_GETDEVCAPS_CAN_PLAY);
	view->records = able(view, MCI_GETDEVCAPS_CAN_RECORD);
	view->saves = able(view, MCI_GETDEVCAPS_CAN_SAVE);
	view->ejects = able(view, MCI_GETDEVCAPS_CAN_EJECT);
	take_picture(view);
	view->configures = view->device && !send(view, MCI_CONFIGURE, MCI_TEST, NULL);
	view->error = 0;
	view->told_mode = ~0u;
	view->told_position = position_of(view);
	fit(view);
	set_range(view);
	set_title(view);
	SetTimer(view->window, TIMER, view->inactive, NULL);
	tell_media(view);
	return 0;
}

static void shut(mci_view *view)
{
	if (!view->device)
		return;
	close_device(view);
	KillTimer(view->window, TIMER);
	view->told_mode = ~0u;
	set_range(view);
	set_title(view);
	fit(view);
	tell_media(view);
}

static LRESULT ask_file(mci_view *view)
{
	OPENFILENAMEW ask = {sizeof(ask)};
	WCHAR name[MAX_PATH] = L"";
	ask.hwndOwner = view->window;
	ask.lpstrFilter = L"*.avi;*.mpg;*.wav;*.mid\0*.avi;*.mpg;*.mpeg;*.wmv;*.wav;*.mid;*.rmi;*.mp3\0*.*\0*.*\0";
	ask.lpstrFile = name;
	ask.nMaxFile = ARRAYSIZE(name);
	ask.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
	return GetOpenFileNameW(&ask) ? open_named(view, name, FALSE) : -1;
}

/* ---- commands ---- */

static LRESULT play(mci_view *view, DWORD_PTR flags, DWORD from, DWORD to)
{
	MCI_DGV_PLAY_PARMS params = {0, from, to};
	const LRESULT result = outcome(view, send(view, MCI_PLAY, flags | (view->repeats && !(flags & MCI_TO) ? MCI_DGV_PLAY_REPEAT : 0), &params));
	look(view);
	return result;
}

static LRESULT simple(mci_view *view, UINT message)
{
	const LRESULT result = outcome(view, send(view, message, 0, NULL));
	look(view);
	return result;
}

static LRESULT moved(mci_view *view, MCIERROR error)
{
	if (view->slider && !view->dragging)
		SendMessageW(view->slider, TBM_SETPOS, TRUE, position_of(view));
	set_title(view);
	return outcome(view, error);
}

static LRESULT seek(mci_view *view, LONG place)
{
	MCI_SEEK_PARMS params = {0, (DWORD)place};
	return moved(view, send(view, MCI_SEEK, place == MCIWND_START ? MCI_SEEK_TO_START : place == MCIWND_END ? MCI_SEEK_TO_END : MCI_TO, &params));
}

static LRESULT step(mci_view *view, LONG frames)
{
	MCI_DGV_STEP_PARMS params = {0, (DWORD)(frames < 0 ? -frames : frames)};
	return moved(view, send(view, MCI_STEP, MCI_DGV_STEP_FRAMES | (frames < 0 ? MCI_DGV_STEP_REVERSE : 0), &params));
}

static LRESULT set_speed(mci_view *view, DWORD speed)
{
	MCI_DGV_SET_PARMS params = {0};
	params.dwSpeed = speed;
	return outcome(view, send(view, MCI_SET, MCI_DGV_SET_SPEED, &params));
}

static LRESULT set_volume(mci_view *view, DWORD volume)
{
	MCI_DGV_SETAUDIO_PARMSW params = {0};
	params.dwItem = MCI_DGV_SETAUDIO_VOLUME;
	params.dwValue = volume;
	return outcome(view, send(view, MCI_SETAUDIO, MCI_DGV_SETAUDIO_ITEM | MCI_DGV_SETAUDIO_VALUE, &params));
}

static LRESULT eject(mci_view *view)
{
	MCI_SET_PARMS params = {0};
	return outcome(view, send(view, MCI_SET, MCI_SET_DOOR_OPEN, &params));
}

static LRESULT save(mci_view *view, const WCHAR *name)
{
	MCI_SAVE_PARMSW params = {0, name};
	return outcome(view, name && (LONG_PTR)name != -1 ? send(view, MCI_SAVE, MCI_SAVE_FILE, &params) : MCIERR_NULL_PARAMETER_BLOCK);
}

static LRESULT set_zoom(mci_view *view, UINT zoom)
{
	view->zoom = zoom;
	fit(view);
	return 0;
}

static LRESULT set_format(mci_view *view, const WCHAR *format)
{
	WCHAR command[200];
	if (!format || lstrlenW(format) > 100)
		return outcome(view, MCIERR_BAD_TIME_FORMAT);
	wsprintfW(command, L"set time format %s", format);
	const LRESULT result = outcome(view, say(view, command, NULL, 0));
	if (!result)
	{
		view->told_position = position_of(view);
		set_range(view);
		set_title(view);
	}
	return result;
}

static LRESULT send_words(mci_view *view, const WCHAR *command)
{
	const LRESULT result = outcome(view, command ? say(view, command, view->answer, ARRAYSIZE(view->answer)) : MCIERR_MISSING_COMMAND_STRING);
	look(view);
	return result;
}

/* A window that gains or loses its bar keeps its picture as large as it was. */
static void change_styles(mci_view *view, DWORD mask, DWORD value)
{
	const DWORD before = (DWORD)GetWindowLongW(view->window, GWL_STYLE);
	const int bar = bar_height(view);
	RECT whole;
	mask &= 0xffff;
	view->styles = (view->styles & ~mask) | (value & mask);
	SetWindowLongW(view->window, GWL_STYLE, (LONG)((before & ~mask) | (value & mask)));
	show_bar(view);
	set_range(view);
	if (view->device)
		set_title(view);
	if (bar_height(view) != bar)
	{
		GetWindowRect(view->window, &whole);
		SetWindowPos(view->window, NULL, 0, 0, whole.right - whole.left, whole.bottom - whole.top + bar_height(view) - bar, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	}
}

static void show_menu(mci_view *view)
{
	static const struct { DWORD hidden; int command; const WCHAR *text; } items[] = {{MCIWNDF_NOOPEN, COMMAND_OPEN, L"&Open..."}, {MCIWNDF_NOOPEN, COMMAND_CLOSE, L"&Close"},
		{0, 0, NULL}, {0, COMMAND_HALF, L"&Half size"}, {0, COMMAND_SAME, L"&Original size"}, {0, COMMAND_TWICE, L"&Double size"}, {0, 0, NULL}, {0, COMMAND_CONFIGURE, L"Con&figure..."}};
	const HMENU menu = CreatePopupMenu();
	POINT place;
	for (int index = 0; index < (int)ARRAYSIZE(items); ++index)
	{
		if (items[index].hidden & styles_of(view))
			continue;
		const BOOL usable = items[index].command == COMMAND_OPEN || (view->device && (items[index].command != COMMAND_CONFIGURE || view->configures));
		AppendMenuW(menu, !items[index].text ? MF_SEPARATOR : usable ? MF_STRING : MF_STRING | MF_GRAYED, items[index].command, items[index].text);
	}
	GetCursorPos(&place);
	TrackPopupMenu(menu, TPM_LEFTALIGN, place.x, place.y, 0, view->window, NULL);
	DestroyMenu(menu);
}

static void carry_out(mci_view *view, int command)
{
	switch (command)
	{
	case COMMAND_PLAY:
		if (mode_of(view) == MCI_MODE_PLAY)
			simple(view, MCI_STOP);
		else
		{
			if (position_of(view) >= start_of(view) + status(view, MCI_STATUS_LENGTH, 0, 0))
				seek(view, MCIWND_START);
			play(view, 0, 0, 0);
		}
		break;
	case COMMAND_MENU: show_menu(view); break;
	case COMMAND_RECORD: simple(view, mode_of(view) == MCI_MODE_RECORD ? MCI_STOP : MCI_RECORD); break;
	case COMMAND_OPEN: ask_file(view); break;
	case COMMAND_CLOSE: shut(view); break;
	case COMMAND_CONFIGURE: simple(view, MCI_CONFIGURE); break;
	case COMMAND_HALF: set_zoom(view, 50); break;
	case COMMAND_SAME: set_zoom(view, 100); break;
	case COMMAND_TWICE: set_zoom(view, 200); break;
	}
}

/* The film follows the thumb, and goes on from where it is let go. */
static void drag(mci_view *view, UINT code)
{
	const LONG place = (LONG)SendMessageW(view->slider, TBM_GETPOS, 0, 0);
	if (code == TB_ENDTRACK)
	{
		const BOOL played = view->dragging == 2;
		view->dragging = FALSE;
		if (played)
			play(view, 0, 0, 0);
		return;
	}
	if (!view->dragging)
		view->dragging = mode_of(view) == MCI_MODE_PLAY ? 2 : TRUE;
	seek(view, place);
}

static BOOL press(mci_view *view, WPARAM key)
{
	const BOOL control = GetKeyState(VK_CONTROL) < 0;
	switch (key)
	{
	case VK_LEFT: step(view, -1); return TRUE;
	case VK_RIGHT: step(view, 1); return TRUE;
	case VK_HOME: seek(view, MCIWND_START); return TRUE;
	case VK_END: seek(view, MCIWND_END); return TRUE;
	case VK_ESCAPE: simple(view, MCI_STOP); return TRUE;
	case VK_SPACE: carry_out(view, COMMAND_PLAY); return TRUE;
	case '1':
	case '2':
	case '3':
		if (control)
			carry_out(view, key == '1' ? COMMAND_HALF : key == '2' ? COMMAND_SAME : COMMAND_TWICE);
		return control;
	}
	return FALSE;
}

static void drop(mci_view *view, WPARAM files)
{
	const HMODULE shell = LoadLibraryW(L"shell32.dll");
	UINT (WINAPI *query)(WPARAM, UINT, WCHAR *, UINT) = shell ? (void *)GetProcAddress(shell, "DragQueryFileW") : NULL;
	void (WINAPI *finish)(WPARAM) = shell ? (void *)GetProcAddress(shell, "DragFinish") : NULL;
	WCHAR name[MAX_PATH];
	if (query && query(files, 0, name, ARRAYSIZE(name)))
		open_named(view, name, FALSE);
	if (finish)
		finish(files);
}

static void paint(const mci_view *view)
{
	PAINTSTRUCT paint;
	const HDC dc = BeginPaint(view->window, &paint);
	if (view->device && view->shows)
	{
		MCI_DGV_UPDATE_PARMS params = {0};
		params.hDC = dc;
		send(view, MCI_UPDATE, MCI_DGV_UPDATE_HDC | MCI_DGV_UPDATE_PAINT, &params);
	}
	else
		FillRect(dc, &paint.rcPaint, GetStockObject(BLACK_BRUSH));
	EndPaint(view->window, &paint);
}

/* ---- messages ---- */

/* A text for a program, in as much room as it has. */
static void give(const WCHAR *text, WPARAM size, void *out, BOOL wide)
{
	if (!size || !out)
		return;
	if (wide)
		lstrcpynW(out, text, (int)size);
	else if (!WideCharToMultiByte(CP_ACP, 0, text, -1, out, (int)size, NULL, NULL))
		((char *)out)[size - 1] = 0;
}

static LRESULT texts(mci_view *view, UINT message, WPARAM size, void *out, BOOL wide)
{
	WCHAR text[MAX_PATH] = L"";
	LRESULT result = 0;
	switch (message)
	{
	case MCIWNDM_GETPOSITIONW:
		result = position_of(view);
		say(view, L"status position", text, ARRAYSIZE(text));
		break;
	case MCIWNDM_GETMODEW:
		result = mode_of(view);
		say(view, L"status mode", text, ARRAYSIZE(text));
		break;
	case MCIWNDM_GETTIMEFORMATW:
		result = status(view, MCI_STATUS_TIME_FORMAT, 0, 0);
		say(view, L"status time format", text, ARRAYSIZE(text));
		break;
	case MCIWNDM_GETFILENAMEW:
		lstrcpynW(text, view->name, ARRAYSIZE(text));
		break;
	case MCIWNDM_GETDEVICEW:
	{
		MCI_SYSINFO_PARMSW params = {0, text, ARRAYSIZE(text)};
		if (view->device)
			send(view, MCI_SYSINFO, MCI_SYSINFO_INSTALLNAME, &params);
		break;
	}
	case MCIWNDM_GETERRORW:
		result = view->error;
		if (!mciGetErrorStringW((MCIERROR)view->error, text, ARRAYSIZE(text)))
			text[0] = 0;
		break;
	case MCIWNDM_RETURNSTRINGW:
		lstrcpynW(text, view->answer, ARRAYSIZE(text));
		break;
	}
	give(text, size, out, wide);
	return result;
}

/* A message that brings a text, with it as wide characters. */
static LRESULT given(mci_view *view, UINT message, WPARAM wparam, const WCHAR *text)
{
	(void)wparam;
	switch (message)
	{
	case MCIWNDM_OPENW: return (LONG_PTR)text == -1 ? ask_file(view) : open_named(view, text, (wparam & MCIWNDOPENF_NEW) != 0);
	case MCIWNDM_NEWW: return open_named(view, text, TRUE);
	case MCIWNDM_SETTIMEFORMATW: return set_format(view, text);
	default: return send_words(view, text);
	}
}

static LRESULT create(HWND window, const CREATESTRUCTW *create)
{
	mci_view *const view = vf_alloc(sizeof(*view));
	const BOOL wide = creating_wide || (create->hwndParent && IsWindowUnicode(create->hwndParent));
	if (!view)
		return -1;
	memset(view, 0, sizeof(*view));
	view->window = window;
	view->owner = create->hwndParent;
	view->zoom = 100;
	view->active = ACTIVE_PERIOD;
	view->inactive = INACTIVE_PERIOD;
	view->told_mode = ~0u;
	view->styles = (DWORD)create->style & 0xffff;
	if (!(create->style & WS_CAPTION))
		view->styles &= ~MCIWNDF_SHOWALL;
	SetWindowLongPtrW(window, 0, (LONG_PTR)view);
	if (!(create->style & (MCIWNDF_NOMENU | MCIWNDF_NOOPEN)))
		SetWindowLongW(window, GWL_EXSTYLE, GetWindowLongW(window, GWL_EXSTYLE) | WS_EX_ACCEPTFILES);
	show_bar(view);
	fit(view);
	set_title(view);
	tell_media(view);
	if (create->lpCreateParams)
		SendMessageW(window, wide ? MCIWNDM_OPENW : MCIWNDM_OPENA, 0, (LPARAM)create->lpCreateParams);
	return 0;
}

static LRESULT CALLBACK mci_window(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	mci_view *const view = (mci_view *)GetWindowLongPtrW(window, 0);
	if (message == WM_CREATE)
		return create(window, (const CREATESTRUCTW *)lparam);
	if (!view)
		return DefWindowProcW(window, message, wparam, lparam);
	switch (message)
	{
	case WM_NCDESTROY:
		close_device(view);
		if (view->pictures)
			DeleteObject(view->pictures);
		SetWindowLongPtrW(window, 0, 0);
		vf_free(view);
		break;
	case WM_SIZE:
		arrange(view);
		tell(view, MCIWNDF_NOTIFYSIZE, MCIWNDM_NOTIFYSIZE, 0);
		return 0;
	case WM_TIMER:
		look(view);
		return 0;
	case WM_PAINT:
		paint(view);
		return 0;
	case WM_ERASEBKGND:
		return 1;
	case WM_COMMAND:
		carry_out(view, LOWORD(wparam));
		return 0;
	case WM_HSCROLL:
		drag(view, LOWORD(wparam));
		return 0;
	case WM_LBUTTONDOWN:
		SetFocus(window);
		return 0;
	case WM_RBUTTONDOWN:
		if (!(styles_of(view) & MCIWNDF_NOMENU))
			show_menu(view);
		return 0;
	case WM_KEYDOWN:
		if (press(view, wparam))
			return 0;
		break;
	case WM_DROPFILES:
		drop(view, wparam);
		return 0;
	case MCIWNDM_OPENW: case MCIWNDM_NEWW: case MCIWNDM_SETTIMEFORMATW: case MCIWNDM_SENDSTRINGW:
		return given(view, message, wparam, (const WCHAR *)lparam);
	case MCIWNDM_OPENA: case MCIWNDM_NEWA: case MCIWNDM_SETTIMEFORMATA: case MCIWNDM_SENDSTRINGA:
	{
		WCHAR text[512];
		const UINT same = message == MCIWNDM_OPENA ? MCIWNDM_OPENW : message + (MCIWNDM_NEWW - MCIWNDM_NEWA);
		if (!lparam || lparam == -1)
			return given(view, same, wparam, (const WCHAR *)lparam);
		if (!MultiByteToWideChar(CP_ACP, 0, (const char *)lparam, -1, text, ARRAYSIZE(text)))
			return outcome(view, MCIERR_FILE_NOT_FOUND);
		return given(view, same, wparam, text);
	}
	case MCIWNDM_GETPOSITIONW: case MCIWNDM_GETMODEW: case MCIWNDM_GETTIMEFORMATW: case MCIWNDM_GETFILENAMEW: case MCIWNDM_GETDEVICEW: case MCIWNDM_GETERRORW: case MCIWNDM_RETURNSTRINGW:
		return texts(view, message, wparam, (void *)lparam, TRUE);
	case MCIWNDM_GETPOSITIONA: case MCIWNDM_GETMODEA: case MCIWNDM_GETTIMEFORMATA: case MCIWNDM_GETFILENAMEA: case MCIWNDM_GETDEVICEA: case MCIWNDM_GETERRORA: case MCIWNDM_RETURNSTRINGA:
		return texts(view, message + (MCIWNDM_NEWW - MCIWNDM_NEWA), wparam, (void *)lparam, FALSE);
	case MCI_PLAY: return play(view, 0, 0, 0);
	case MCIWNDM_PLAYFROM: return play(view, MCI_FROM, (DWORD)lparam, 0);
	case MCIWNDM_PLAYTO: return play(view, MCI_TO, 0, (DWORD)lparam);
	case MCIWNDM_PLAYREVERSE: return play(view, MCI_DGV_PLAY_REVERSE, 0, 0);
	case MCI_STOP: case MCI_PAUSE: case MCI_RESUME: case MCI_RECORD: case MCI_CONFIGURE:
		return simple(view, message);
	case MCI_SEEK: return seek(view, (LONG)lparam);
	case MCI_STEP: return step(view, (LONG)lparam);
	case MCI_SAVE: return save(view, (const WCHAR *)lparam);
	case MCI_CLOSE:
		shut(view);
		return view->error = 0;
	case MCIWNDM_EJECT: return eject(view);
	case MCIWNDM_GETDEVICEID: return view->device;
	case MCIWNDM_GETALIAS: return view->alias;
	case MCIWNDM_GETSTART: return start_of(view);
	case MCIWNDM_GETLENGTH: return status(view, MCI_STATUS_LENGTH, 0, 0);
	case MCIWNDM_GETEND: return start_of(view) + status(view, MCI_STATUS_LENGTH, 0, 0);
	case MCIWNDM_SETZOOM: return set_zoom(view, (UINT)lparam);
	case MCIWNDM_GETZOOM: return view->zoom;
	case MCIWNDM_SETVOLUME: return set_volume(view, (DWORD)lparam);
	case MCIWNDM_GETVOLUME: return status(view, MCI_DGV_STATUS_VOLUME, 0, 1000);
	case MCIWNDM_SETSPEED: return set_speed(view, (DWORD)lparam);
	case MCIWNDM_GETSPEED: return status(view, MCI_DGV_STATUS_SPEED, 0, 1000);
	case MCIWNDM_SETREPEAT:
		view->repeats = lparam != 0;
		return 0;
	case MCIWNDM_GETREPEAT: return view->repeats;
	case MCIWNDM_SETACTIVETIMER: case MCIWNDM_SETINACTIVETIMER: case MCIWNDM_SETTIMERS:
		if (message != MCIWNDM_SETINACTIVETIMER)
			view->active = (UINT)wparam;
		if (message != MCIWNDM_SETACTIVETIMER)
			view->inactive = message == MCIWNDM_SETTIMERS ? (UINT)lparam : (UINT)wparam;
		if (view->device)
			SetTimer(window, TIMER, mode_of(view) == MCI_MODE_PLAY ? view->active : view->inactive, NULL);
		return 0;
	case MCIWNDM_GETACTIVETIMER: return view->active;
	case MCIWNDM_GETINACTIVETIMER: return view->inactive;
	case MCIWNDM_REALIZE:
	{
		MCI_GENERIC_PARMS params = {0};
		return outcome(view, send(view, MCI_REALIZE, wparam ? MCI_DGV_REALIZE_BKGD : MCI_DGV_REALIZE_NORM, &params));
	}
	case MCIWNDM_VALIDATEMEDIA:
		set_range(view);
		look(view);
		return 0;
	case MCIWNDM_CHANGESTYLES:
		change_styles(view, (DWORD)wparam, (DWORD)lparam);
		return 0;
	case MCIWNDM_GETSTYLES: return styles_of(view);
	case MCIWNDM_GET_SOURCE: return where(view, MCI_DGV_WHERE_SOURCE, (RECT *)lparam);
	case MCIWNDM_PUT_SOURCE: return put(view, MCI_DGV_PUT_SOURCE, (const RECT *)lparam);
	case MCIWNDM_GET_DEST: return where(view, MCI_DGV_WHERE_DESTINATION, (RECT *)lparam);
	case MCIWNDM_PUT_DEST: return put(view, MCI_DGV_PUT_DESTINATION, (const RECT *)lparam);
	case MCIWNDM_CAN_PLAY: return view->plays;
	case MCIWNDM_CAN_WINDOW: return view->shows;
	case MCIWNDM_CAN_RECORD: return view->records;
	case MCIWNDM_CAN_SAVE: return view->saves;
	case MCIWNDM_CAN_EJECT: return view->ejects;
	case MCIWNDM_CAN_CONFIG: return view->configures;
	case MCIWNDM_GETPALETTE: return status(view, MCI_DGV_STATUS_HPAL, 0, 0);
	case MCIWNDM_SETOWNER:
	{
		WCHAR name[MAX_PATH];
		if (!MultiByteToWideChar(CP_ACP, 0, (const char *)lparam, -1, name, ARRAYSIZE(name)))
			return MCIERR_FILE_NOT_FOUND;
		return open_named(window, name);
	}
	case MCIWNDM_GETERRORW:
		return error_text(data, wparam, (void *)lparam, TRUE);
	case MCIWNDM_GETERRORA:
		return error_text(data, wparam, (void *)lparam, FALSE);
	case MCI_PLAY:
	case MCI_RECORD:
		return data->error = MCIERR_DEVICE_NOT_INSTALLED;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

BOOL VFWAPIV MCIWndRegisterClass(void)
{
	WNDCLASSW info;
	memset(&info, 0, sizeof(info));
	info.style = CS_DBLCLKS | CS_GLOBALCLASS;
	info.lpfnWndProc = mci_window;
	info.cbWndExtra = sizeof(void *);
	info.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	info.lpszClassName = class_name;
	return RegisterClassW(&info) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

HWND VFWAPIV MCIWndCreateW(HWND parent, HINSTANCE instance, DWORD style, LPCWSTR name)
{
	HWND window;
	DWORD window_style = style;
	if ((style & (WS_POPUP | WS_CHILD)) == (WS_POPUP | WS_CHILD))
	{
		SetLastError(ERROR_INVALID_MENU_HANDLE);
		return NULL;
	}
	if (!(style & (WS_POPUP | WS_CHILD)))
		window_style |= parent ? WS_VISIBLE | WS_CHILD | WS_BORDER : WS_VISIBLE | WS_OVERLAPPEDWINDOW;
	MCIWndRegisterClass();
	creating_wide++;
	window = CreateWindowExW(0, class_name, NULL, window_style | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 300, 0, parent,
		parent && (window_style & WS_CHILD) ? (HMENU)66 : NULL, instance, (void *)name);
	creating_wide--;
	return window;
}

HWND VFWAPIV MCIWndCreateA(HWND parent, HINSTANCE instance, DWORD style, LPCSTR name)
{
	WCHAR wide[MAX_PATH];
	if (name)
		MultiByteToWideChar(CP_ACP, 0, name, -1, wide, ARRAYSIZE(wide));
	return MCIWndCreateW(parent, instance, style, name ? wide : NULL);
}

BOOL WINAPI GetOpenFileNamePreviewA(OPENFILENAMEA *info)
{
	return GetOpenFileNameA(info);
}

BOOL WINAPI GetOpenFileNamePreviewW(OPENFILENAMEW *info)
{
	return GetOpenFileNameW(info);
}

BOOL WINAPI GetSaveFileNamePreviewA(OPENFILENAMEA *info)
{
	return GetSaveFileNameA(info);
}

BOOL WINAPI GetSaveFileNamePreviewW(OPENFILENAMEW *info)
{
	return GetSaveFileNameW(info);
}

void vf_unavailable(void)
{
	RaiseException(0xC0000002, EXCEPTION_NONCONTINUABLE, 0, NULL);
}
