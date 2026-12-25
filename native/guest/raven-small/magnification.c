/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* magnification.dll: the magnifier. A window of its class shows a part of the screen larger or in other colors; the whole screen is the host's
   to magnify, so what a program asks for it is kept and answered but not shown. */
#include <windows.h>
#include <magnification.h>

#define EXPORT __declspec(dllexport)
#define WINDOWS_KEPT 16
/* MW_FILTERMODE_EXCLUDE, MW_FILTERMODE_INCLUDE */
#define EXCLUDE 0

typedef BOOL (CALLBACK *scaling)(HWND, void *, MAGIMAGEHEADER, void *, MAGIMAGEHEADER, RECT, RECT, HRGN);

/* What a magnifier window shows, behind a pointer in its extra bytes. */
typedef struct {
	RECT source;
	MAGTRANSFORM transform;
	MAGCOLOREFFECT colors;
	scaling callback;
	DWORD mode;
	int count;
	HWND windows[WINDOWS_KEPT];
} lens;

static const MAGCOLOREFFECT same_colors = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, 1, 0}, {0, 0, 0, 0, 1}}};
static const WCHAR class_name[] = L"Magnifier";
static HINSTANCE module;
static struct {
	LONG users;
	float level;
	int x, y;
	MAGCOLOREFFECT colors;
	BOOL cursor, input;
	RECT from, to;
} screen = {0, 1, 0, 0, {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, 1, 0}, {0, 0, 0, 0, 1}}}, TRUE, FALSE, {0}, {0}};

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

static lens *lens_of(HWND window)
{
	WCHAR name[16];
	lens *self = NULL;
	if (GetClassNameW(window, name, ARRAYSIZE(name)) && !lstrcmpiW(name, class_name) && GetWindowThreadProcessId(window, NULL))
		self = (lens *)GetWindowLongPtrW(window, 0);
	if (!self)
		SetLastError(ERROR_INVALID_WINDOW_HANDLE);
	return self;
}

static BYTE mixed(const MAGCOLOREFFECT *colors, int out, float red, float green, float blue)
{
	const float value = red * colors->transform[0][out] + green * colors->transform[1][out] + blue * colors->transform[2][out] + colors->transform[3][out] +
		colors->transform[4][out];
	return value <= 0 ? 0 : value >= 1 ? 255 : (BYTE)(value * 255 + 0.5f);
}

static BOOL plain_colors(const MAGCOLOREFFECT *colors)
{
	const BYTE *const one = (const BYTE *)colors, *const other = (const BYTE *)&same_colors;
	for (SIZE_T index = 0; index < sizeof *colors; ++index)
		if (one[index] != other[index])
			return FALSE;
	return TRUE;
}

static void paint(HWND window, const lens *self, HDC out)
{
	const HDC from = GetDC(NULL), memory = CreateCompatibleDC(out);
	const int width = self->source.right - self->source.left, height = self->source.bottom - self->source.top;
	BITMAPINFOHEADER format = {sizeof format, width, -height, 1, 32, BI_RGB};
	BYTE *bits;
	const HBITMAP bitmap = width > 0 && height > 0 ? CreateDIBSection(memory, (BITMAPINFO *)&format, DIB_RGB_COLORS, (void **)&bits, NULL, 0) : NULL;
	if (bitmap) {
		const HGDIOBJ before = SelectObject(memory, bitmap);
		RECT area;
		GetClientRect(window, &area);
		BitBlt(memory, 0, 0, width, height, from, self->source.left, self->source.top, SRCCOPY);
		GdiFlush();
		if (!plain_colors(&self->colors))
			for (BYTE *at = bits; at < bits + 4 * (SIZE_T)width * height; at += 4) {
				const float blue = at[0] / 255.0f, green = at[1] / 255.0f, red = at[2] / 255.0f;
				at[2] = mixed(&self->colors, 0, red, green, blue);
				at[1] = mixed(&self->colors, 1, red, green, blue);
				at[0] = mixed(&self->colors, 2, red, green, blue);
			}
		StretchBlt(out, 0, 0, (int)(width * self->transform.v[0][0]), (int)(height * self->transform.v[1][1]), memory, 0, 0, width, height, SRCCOPY);
		SelectObject(memory, before);
		DeleteObject(bitmap);
	}
	DeleteDC(memory);
	ReleaseDC(NULL, from);
}

static LRESULT CALLBACK lens_message(HWND window, UINT message, WPARAM wide, LPARAM number)
{
	lens *self = (lens *)GetWindowLongPtrW(window, 0);
	PAINTSTRUCT area;
	switch (message) {
	case WM_NCCREATE:
		if (!(self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self)))
			return FALSE;
		self->transform.v[0][0] = self->transform.v[1][1] = self->transform.v[2][2] = 1;
		self->colors = same_colors;
		SetWindowLongPtrW(window, 0, (LONG_PTR)self);
		break;
	case WM_NCDESTROY:
		SetWindowLongPtrW(window, 0, 0);
		if (self)
			HeapFree(GetProcessHeap(), 0, self);
		break;
	case WM_PAINT:
		BeginPaint(window, &area);
		if (self)
			paint(window, self, area.hdc);
		EndPaint(window, &area);
		return 0;
	}
	return DefWindowProcW(window, message, wide, number);
}

EXPORT WINBOOL WINAPI MagInitialize(void)
{
	WNDCLASSW class = {CS_GLOBALCLASS, lens_message, 0, sizeof(void *), module, NULL, NULL, NULL, NULL, class_name};
	if (InterlockedIncrement(&screen.users) == 1)
		RegisterClassW(&class);
	return TRUE;
}

EXPORT WINBOOL WINAPI MagUninitialize(void)
{
	if (screen.users <= 0)
		return FALSE;
	if (!InterlockedDecrement(&screen.users))
		UnregisterClassW(class_name, module);
	return TRUE;
}

EXPORT WINBOOL WINAPI MagSetWindowSource(HWND window, RECT source)
{
	lens *const self = lens_of(window);
	if (!self)
		return FALSE;
	self->source = source;
	return InvalidateRect(window, NULL, FALSE);
}

EXPORT WINBOOL WINAPI MagGetWindowSource(HWND window, RECT *source)
{
	const lens *const self = lens_of(window);
	if (!self || !source)
		return self ? refuse(ERROR_INVALID_PARAMETER) : FALSE;
	*source = self->source;
	return TRUE;
}
