/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: ChooseColor. The basic colors and the program's sixteen custom ones are two grids; the wider form adds the
 * field of hues and saturations, the bar of luminosities and the numbers, which all move together. The control numbers are those of
 * colordlg.h, which programs use in templates and hooks of their own. */
#include "commdlg.h"
#include <colordlg.h>

/* Hue runs from 0 to 239, saturation and luminosity from 0 to 240, as the numbers of the dialog do. */
#define RANGE 240
#define COLUMNS 8

typedef struct ColorDialog {
	CHOOSECOLORW *request;
	Hook hook;
	COLORREF color;
	int hue, saturation, luminosity;
	/* The place in the custom colors the next one is added at. */
	int next;
	BOOL full, setting;
	UINT accepted, set_color;
} ColorDialog;

static const DWORD basic_colors[48] = {
	0xff8080, 0xffff80, 0x80ff80, 0x00ff80, 0x80ffff, 0x0080ff, 0xff80c0, 0xff80ff, 0xff0000, 0xffff00, 0x80ff00, 0x00ff40, 0x00ffff, 0x0080c0, 0x8080c0, 0xff00ff,
	0x804040, 0xff8040, 0x00ff00, 0x008080, 0x004080, 0x8080ff, 0x800040, 0xff0080, 0x800000, 0xff8000, 0x008000, 0x008040, 0x0000ff, 0x0000a0, 0x800080, 0x8000ff,
	0x400000, 0x804000, 0x004000, 0x004040, 0x000080, 0x000040, 0x400040, 0x400080, 0x000000, 0x808000, 0x808040, 0x808080, 0x408080, 0xc0c0c0, 0x400040, 0xffffff,
};

static COLORREF basic(int index) { return RGB(basic_colors[index] >> 16, basic_colors[index] >> 8, basic_colors[index]); }

static int limited(int value, int low, int high) { return value < low ? low : value > high ? high : value; }

static void to_hsl(COLORREF color, int *hue, int *saturation, int *luminosity)
{
	const int red = GetRValue(color), green = GetGValue(color), blue = GetBValue(color);
	const int high = max(red, max(green, blue)), low = min(red, min(green, blue)), sum = high + low, spread = high - low;
	*luminosity = (sum * RANGE + 255) / 510;
	if (!spread) {
		*saturation = 0;
		*hue = RANGE * 2 / 3;
		return;
	}
	const int room = *luminosity <= RANGE / 2 ? sum : 510 - sum;
	*saturation = (spread * RANGE + room / 2) / room;
	const int from_red = ((high - red) * (RANGE / 6) + spread / 2) / spread, from_green = ((high - green) * (RANGE / 6) + spread / 2) / spread;
	const int from_blue = ((high - blue) * (RANGE / 6) + spread / 2) / spread;
	*hue = high == red ? from_blue - from_green : high == green ? RANGE / 3 + from_red - from_blue : RANGE * 2 / 3 + from_green - from_red;
	*hue = (*hue + RANGE) % RANGE;
}

static int channel(int low, int high, int hue)
{
	hue = (hue + RANGE) % RANGE;
	int value = low;
	if (hue < RANGE / 6)
		value = low + ((high - low) * hue + RANGE / 12) / (RANGE / 6);
	else if (hue < RANGE / 2)
		value = high;
	else if (hue < RANGE * 2 / 3)
		value = low + ((high - low) * (RANGE * 2 / 3 - hue) + RANGE / 12) / (RANGE / 6);
	return limited((value * 255 + RANGE / 2) / RANGE, 0, 255);
}

static COLORREF from_hsl(int hue, int saturation, int luminosity)
{
	const int high = luminosity <= RANGE / 2 ? (luminosity * (RANGE + saturation) + RANGE / 2) / RANGE :
		luminosity + saturation - (luminosity * saturation + RANGE / 2) / RANGE;
	const int low = 2 * luminosity - high;
	return RGB(channel(low, high, hue + RANGE / 3), channel(low, high, hue), channel(low, high, hue - RANGE / 3));
}

static ColorDialog *dialog_of(HWND window) { return GetPropW(window, L"RavenColorDialog"); }

static void show_numbers(HWND window, ColorDialog *dialog, int except)
{
	const struct { int id, value; } fields[] = {{COLOR_HUE, dialog->hue}, {COLOR_SAT, dialog->saturation}, {COLOR_LUM, dialog->luminosity},
		{COLOR_RED, GetRValue(dialog->color)}, {COLOR_GREEN, GetGValue(dialog->color)}, {COLOR_BLUE, GetBValue(dialog->color)}};
	dialog->setting = TRUE;
	for (int index = 0; index < 6; ++index)
		if (fields[index].id != except)
			SetDlgItemInt(window, fields[index].id, (UINT)fields[index].value, FALSE);
	dialog->setting = FALSE;
	static const int drawn[] = {COLOR_RAINBOW, COLOR_LUMSCROLL, COLOR_CURRENT, COLOR_BOX1, COLOR_CUSTOM1};
	for (int index = 0; index < 5; ++index)
		if (GetDlgItem(window, drawn[index]))
			InvalidateRect(GetDlgItem(window, drawn[index]), NULL, FALSE);
}

static void set_color(HWND window, ColorDialog *dialog, COLORREF color)
{
	dialog->color = color & 0xffffff;
	to_hsl(dialog->color, &dialog->hue, &dialog->saturation, &dialog->luminosity);
	show_numbers(window, dialog, 0);
}

static void set_hsl(HWND window, ColorDialog *dialog, int hue, int saturation, int luminosity)
{
	dialog->hue = limited(hue, 0, RANGE - 1);
	dialog->saturation = limited(saturation, 0, RANGE);
	dialog->luminosity = limited(luminosity, 0, RANGE);
	dialog->color = from_hsl(dialog->hue, dialog->saturation, dialog->luminosity);
	show_numbers(window, dialog, 0);
}

/* A grid of colors: the chosen one has a frame, the one with the keyboard a focus rectangle. */
static void draw_grid(HDC dc, const RECT *area, const ColorDialog *dialog, BOOL custom, int focus)
{
	const int rows = custom ? 2 : 6, wide = area->right / COLUMNS, high = area->bottom / rows;
	FillRect(dc, area, GetSysColorBrush(COLOR_BTNFACE));
	for (int index = 0; index < rows * COLUMNS; ++index) {
		const COLORREF color = custom ? dialog->request->lpCustColors[index] & 0xffffff : basic(index);
		RECT cell = {index % COLUMNS * wide + 2, index / COLUMNS * high + 2, (index % COLUMNS + 1) * wide - 2, (index / COLUMNS + 1) * high - 2};
		if (color == dialog->color)
			FrameRect(dc, &cell, GetSysColorBrush(COLOR_WINDOWTEXT));
		if (index == focus)
			DrawFocusRect(dc, &cell);
		InflateRect(&cell, -2, -2);
		const HBRUSH brush = CreateSolidBrush(color);
		FillRect(dc, &cell, brush);
		DeleteObject(brush);
		DrawEdge(dc, &cell, BDR_SUNKENOUTER, BF_RECT);
	}
}

/* The hues across and the saturations down, at half luminosity, with a cross at the color; or the luminosities of the color, with a
 * mark beside the one it has. */
static void draw_field(HDC dc, const RECT *area, const ColorDialog *dialog, BOOL bar)
{
	const int wide = area->right, high = area->bottom;
	BITMAPINFO info;
	DWORD *pixels = wide > 1 && high > 1 ? ALLOC((SIZE_T)wide * high * 4) : NULL;
	if (!pixels)
		return;
	ZeroMemory(&info, sizeof info);
	info.bmiHeader.biSize = sizeof info.bmiHeader;
	info.bmiHeader.biWidth = wide;
	info.bmiHeader.biHeight = -high;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	for (int y = 0; y < high; ++y) {
		const int up = RANGE - y * RANGE / (high - 1);
		COLORREF color = from_hsl(dialog->hue, dialog->saturation, up);
		for (int x = 0; x < wide; ++x) {
			if (!bar)
				color = from_hsl(x * (RANGE - 1) / (wide - 1), up, RANGE / 2);
			pixels[y * wide + x] = (DWORD)GetRValue(color) << 16 | (DWORD)GetGValue(color) << 8 | GetBValue(color);
		}
	}
	SetDIBitsToDevice(dc, 0, 0, wide, high, 0, 0, 0, high, pixels, &info, DIB_RGB_COLORS);
	FREE(pixels);
	const int y = (RANGE - (bar ? dialog->luminosity : dialog->saturation)) * (high - 1) / RANGE, x = dialog->hue * (wide - 1) / (RANGE - 1);
	const RECT across = {bar ? 0 : x - 5, y - 1, bar ? wide : x + 6, y + 1}, down = {x - 1, y - 5, x + 1, y + 6};
	FillRect(dc, &across, GetStockObject(bar && dialog->luminosity < RANGE / 2 ? WHITE_BRUSH : BLACK_BRUSH));
	if (!bar)
		FillRect(dc, &down, GetStockObject(BLACK_BRUSH));
}

static void paint_surface(HWND window, ColorDialog *dialog, int id)
{
	PAINTSTRUCT paint;
	RECT area;
	const HDC dc = BeginPaint(window, &paint);
	GetClientRect(window, &area);
	if (id == COLOR_BOX1 || id == COLOR_CUSTOM1) {
		draw_grid(dc, &area, dialog, id == COLOR_CUSTOM1, GetFocus() == window ? (int)GetWindowLongPtrW(window, GWLP_USERDATA) : -1);
	} else if (id == COLOR_CURRENT) {
		const HBRUSH brush = CreateSolidBrush(dialog->color);
		FillRect(dc, &area, brush);
		DeleteObject(brush);
	} else {
		draw_field(dc, &area, dialog, id == COLOR_LUMSCROLL);
	}
	EndPaint(window, &paint);
}

/* The color at a cell of a grid becomes the dialog's; a cell of the custom ones is also where the next color is added. */
static void take_cell(HWND window, ColorDialog *dialog, int id, int cell)
{
	const int count = id == COLOR_CUSTOM1 ? 16 : 48;
	cell = limited(cell, 0, count - 1);
	SetWindowLongPtrW(window, GWLP_USERDATA, cell);
	if (id == COLOR_CUSTOM1)
		dialog->next = cell;
	set_color(GetParent(window), dialog, id == COLOR_CUSTOM1 ? dialog->request->lpCustColors[cell] : basic(cell));
}

static void take_point(HWND window, ColorDialog *dialog, int id, LPARAM point)
{
	RECT area;
	GetClientRect(window, &area);
	const int x = limited((short)LOWORD(point), 0, area.right - 1), y = limited((short)HIWORD(point), 0, area.bottom - 1);
	if (id == COLOR_BOX1 || id == COLOR_CUSTOM1)
		take_cell(window, dialog, id, limited(y / (area.bottom / (id == COLOR_CUSTOM1 ? 2 : 6)), 0, id == COLOR_CUSTOM1 ? 1 : 5) * COLUMNS +
			limited(x / (area.right / COLUMNS), 0, COLUMNS - 1));
	else if (id == COLOR_LUMSCROLL)
		set_hsl(GetParent(window), dialog, dialog->hue, dialog->saturation, RANGE - y * RANGE / (area.bottom - 1));
	else if (id == COLOR_RAINBOW)
		set_hsl(GetParent(window), dialog, x * (RANGE - 1) / (area.right - 1), RANGE - y * RANGE / (area.bottom - 1), dialog->luminosity);
}

static BOOL take_key(HWND window, ColorDialog *dialog, int id, WPARAM key)
{
	const int across = key == VK_RIGHT ? 1 : key == VK_LEFT ? -1 : 0, down = key == VK_DOWN ? 1 : key == VK_UP ? -1 : 0;
	if (!across && !down)
		return FALSE;
	if (id == COLOR_BOX1 || id == COLOR_CUSTOM1)
		take_cell(window, dialog, id, (int)GetWindowLongPtrW(window, GWLP_USERDATA) + across + down * COLUMNS);
	else if (id == COLOR_LUMSCROLL)
		set_hsl(GetParent(window), dialog, dialog->hue, dialog->saturation, dialog->luminosity - down);
	else
		set_hsl(GetParent(window), dialog, dialog->hue + across, dialog->saturation - down, dialog->luminosity);
	return TRUE;
}

/* The controls that are drawn here, in the place of the template's plain ones. */
static LRESULT CALLBACK surface_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	ColorDialog *dialog = dialog_of(GetParent(window));
	const int id = GetDlgCtrlID(window);
	if (dialog)
		switch (message) {
		case WM_PAINT:
			paint_surface(window, dialog, id);
			return 0;
		case WM_ERASEBKGND:
			return 1;
		case WM_NCHITTEST:
			return HTCLIENT;
		case WM_GETDLGCODE:
			return DLGC_WANTARROWS;
		case WM_LBUTTONDOWN:
			SetFocus(window);
			SetCapture(window);
			take_point(window, dialog, id, lparam);
			return 0;
		case WM_MOUSEMOVE:
			if (GetCapture() == window)
				take_point(window, dialog, id, lparam);
			return 0;
		case WM_LBUTTONUP:
			ReleaseCapture();
			return 0;
		case WM_LBUTTONDBLCLK:
			if (id == COLOR_BOX1 || id == COLOR_CUSTOM1)
				PostMessageW(GetParent(window), WM_COMMAND, IDOK, 0);
			return 0;
		case WM_KEYDOWN:
			if (take_key(window, dialog, id, wparam))
				return 0;
			break;
		case WM_SETFOCUS:
		case WM_KILLFOCUS:
			InvalidateRect(window, NULL, FALSE);
			return 0;
		}
	return DefWindowProcW(window, message, wparam, lparam);
}

/* The dialog is as wide as its left half until the custom colors are defined. */
static void set_width(HWND window, ColorDialog *dialog, BOOL full)
{
	RECT place, client, width = {0, 0, full ? 298 : 150, 0};
	dialog->full = full;
	if (GetDlgItem(window, COLOR_MIX))
		EnableWindow(GetDlgItem(window, COLOR_MIX), !full && !(dialog->request->Flags & CC_PREVENTFULLOPEN));
	static const int right[] = {COLOR_RAINBOW, COLOR_LUMSCROLL, COLOR_HUE, COLOR_SAT, COLOR_LUM, COLOR_RED, COLOR_GREEN, COLOR_BLUE, COLOR_ADD};
	for (int index = 0; index < 9; ++index)
		if (GetDlgItem(window, right[index]))
			EnableWindow(GetDlgItem(window, right[index]), full);
	/* A program's own template keeps the width it has. */
	if (!GetDlgItem(window, COLOR_SOLID_RIGHT))
		return;
	GetWindowRect(window, &place);
	GetClientRect(window, &client);
	MapDialogRect(window, &width);
	SetWindowPos(window, NULL, 0, 0, place.right - place.left - client.right + width.right, place.bottom - place.top, SWP_NOMOVE | SWP_NOZORDER);
}

static void start(HWND window, ColorDialog *dialog)
{
	static const int drawn[] = {COLOR_RAINBOW, COLOR_LUMSCROLL, COLOR_CURRENT, COLOR_BOX1, COLOR_CUSTOM1};
	SetPropW(window, L"RavenColorDialog", dialog);
	for (int index = 0; index < 5; ++index)
		if (GetDlgItem(window, drawn[index]))
			SetWindowLongPtrW(GetDlgItem(window, drawn[index]), GWLP_WNDPROC, (LONG_PTR)surface_proc);
	for (int id = COLOR_HUE; id <= COLOR_BLUE; ++id)
		SendDlgItemMessageW(window, id, EM_LIMITTEXT, 3, 0);
	if (!(dialog->request->Flags & CC_SHOWHELP) && GetDlgItem(window, pshHelp))
		ShowWindow(GetDlgItem(window, pshHelp), SW_HIDE);
	set_color(window, dialog, dialog->request->Flags & CC_RGBINIT ? dialog->request->rgbResult : 0);
	set_width(window, dialog, (dialog->request->Flags & CC_FULLOPEN) != 0);
}

/* A number typed in a field: the other form of the color follows it. */
static void take_number(HWND window, ColorDialog *dialog, int id)
{
	BOOL read;
	const int value = (int)GetDlgItemInt(window, id, &read, FALSE), highest = id == COLOR_HUE ? RANGE - 1 : id < COLOR_RED ? RANGE : 255;
	if (dialog->setting || !read)
		return;
	const int number = limited(value, 0, highest);
	if (id < COLOR_RED) {
		*(id == COLOR_HUE ? &dialog->hue : id == COLOR_SAT ? &dialog->saturation : &dialog->luminosity) = number;
		dialog->color = from_hsl(dialog->hue, dialog->saturation, dialog->luminosity);
	} else {
		const int shift = (id - COLOR_RED) * 8;
		dialog->color = (dialog->color & ~(255u << shift)) | (COLORREF)number << shift;
		to_hsl(dialog->color, &dialog->hue, &dialog->saturation, &dialog->luminosity);
	}
	show_numbers(window, dialog, number == value ? id : 0);
}

static BOOL command(HWND window, ColorDialog *dialog, int id, int code)
{
	switch (id) {
	case IDOK: {
		CHOOSECOLORW *request = dialog->request;
		const COLORREF before = request->rgbResult;
		request->rgbResult = dialog->color;
		/* The hook may look at the color and keep the dialog open. */
		if (dialog->hook && dialog->hook(window, dialog->accepted, 0, (LPARAM)request)) {
			request->rgbResult = before;
			return TRUE;
		}
		EndDialog(window, IDOK);
		return TRUE;
	}
	case IDCANCEL:
		EndDialog(window, IDCANCEL);
		return TRUE;
	case COLOR_MIX:
		set_width(window, dialog, TRUE);
		return TRUE;
	case COLOR_ADD:
		dialog->request->lpCustColors[dialog->next] = dialog->color;
		dialog->next = (dialog->next + 1) % 16;
		show_numbers(window, dialog, 0);
		return TRUE;
	case pshHelp:
		ask_help(window, dialog->request->hwndOwner, dialog->request);
		return TRUE;
	}
	if (id < COLOR_HUE || id > COLOR_BLUE || code != EN_CHANGE)
		return FALSE;
	take_number(window, dialog, id);
	return TRUE;
}
