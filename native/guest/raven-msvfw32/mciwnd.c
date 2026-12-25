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
		else
			*(char *)text = 0;
	}
	return data->error;
}

static LRESULT CALLBACK mci_window(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	window_data *data = (window_data *)GetWindowLongPtrW(window, 0);
	switch (message)
	{
	case WM_CREATE:
	{
		const CREATESTRUCTW *create = (const CREATESTRUCTW *)lparam;
		if (!(data = vf_alloc(sizeof(*data))))
			return -1;
		SetWindowLongPtrW(window, 0, (LONG_PTR)data);
		if (create->lpCreateParams)
			SendMessageW(window, creating_wide || (create->hwndParent && IsWindowUnicode(create->hwndParent)) ? MCIWNDM_OPENW : MCIWNDM_OPENA, 0, (LPARAM)create->lpCreateParams);
		return 0;
	}
	case WM_NCDESTROY:
		vf_free(data);
		SetWindowLongPtrW(window, 0, 0);
		break;
	case MCIWNDM_OPENW:
		return open_named(window, (const WCHAR *)lparam);
	case MCIWNDM_OPENA:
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
