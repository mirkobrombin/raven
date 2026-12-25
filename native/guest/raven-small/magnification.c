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
