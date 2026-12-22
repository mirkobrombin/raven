/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: shlwapi's paths shortened to a width in pixels. The name of the file stays as long as it can, folders before it
 * give way to an ellipsis, and a name too wide on its own loses its end. */
#define WIN32_LEAN_AND_MEAN
#define _SHLWAPI_
#include <windows.h>
#include <string.h>

#include "shell.h"

static BOOL fits(HDC dc, const WCHAR *text, int length, UINT width)
{
	SIZE size;
	return GetTextExtentPoint32W(dc, text, length, &size) && (UINT)size.cx <= width;
}

/* The first characters of the text, an ellipsis, and the rest from a place on. */
static int shorten(WCHAR *out, const WCHAR *text, int kept, const WCHAR *rest)
{
	memcpy(out, text, kept * sizeof(WCHAR));
	out[kept] = 0;
	lstrcatW(out, L"...");
	if (rest)
		lstrcatW(out, rest);
	return lstrlenW(out);
}

/* The longest form of each kind is found by halves, as text of more characters is never narrower. */
static int longest(HDC dc, WCHAR *out, const WCHAR *text, int most, const WCHAR *rest, UINT width)
{
	int low = -1, high = most;
	while (low < high) {
		const int middle = low + (high - low + 1) / 2;
		if (fits(dc, out, shorten(out, text, middle, rest), width))
			low = middle;
		else
			high = middle - 1;
	}
	return low;
}

BOOL WINAPI PathCompactPathW(HDC dc, LPWSTR path, UINT width)
{
	WCHAR shorter[MAX_PATH + 8];
	const WCHAR *file;
	HDC own = NULL;
	int length, kept;
	BOOL found = TRUE;
	if (!path)
		return FALSE;
	length = lstrlenW(path);
	if (!length || length >= MAX_PATH)
		return !length;
	if (!dc && !(dc = own = CreateCompatibleDC(NULL)))
		return FALSE;
	if (!fits(dc, path, length, width)) {
		file = file_part(path);
		if (file > path && file[-1] == L'\\')
			--file;
		kept = file > path ? longest(dc, shorter, path, (int)(file - path), file, width) : -1;
		if (kept >= 0) {
			shorten(shorter, path, kept, file);
		} else {
			/* Not even the file's name goes in after an ellipsis. */
			const WCHAR *name = *file == L'\\' ? file + 1 : file;
			kept = longest(dc, shorter, name, lstrlenW(name), NULL, width);
			found = kept >= 0;
			shorten(shorter, name, found ? kept : 0, NULL);
		}
		lstrcpyW(path, shorter);
	}
	if (own)
		DeleteDC(own);
	return found;
}

BOOL WINAPI PathCompactPathA(HDC dc, LPSTR path, UINT width)
{
	WCHAR wide[MAX_PATH];
	BOOL found;
	if (!path || !MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH))
		return FALSE;
	found = PathCompactPathW(dc, wide, width);
	WideCharToMultiByte(CP_ACP, 0, wide, -1, path, MAX_PATH, NULL, NULL);
	return found;
}

/* The path goes to a control of a dialog in the control's font. */
void WINAPI PathSetDlgItemPathW(HWND dialog, int identifier, LPCWSTR path)
{
	WCHAR text[MAX_PATH];
	RECT client;
	HWND control = GetDlgItem(dialog, identifier);
	HFONT font;
	HGDIOBJ before;
	HDC dc;
	if (!control)
		return;
	copy_text(text, MAX_PATH, path);
	GetClientRect(control, &client);
	dc = GetDC(control);
	font = (HFONT)SendMessageW(control, WM_GETFONT, 0, 0);
	before = font ? SelectObject(dc, font) : NULL;
	PathCompactPathW(dc, text, client.right);
	if (before)
		SelectObject(dc, before);
	ReleaseDC(control, dc);
	SetWindowTextW(control, text);
}

void WINAPI PathSetDlgItemPathA(HWND dialog, int identifier, LPCSTR path)
{
	WCHAR wide[MAX_PATH] = L"";
	if (path)
		MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH);
	PathSetDlgItemPathW(dialog, identifier, wide);
}
