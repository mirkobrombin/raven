/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the pictures of objects shown as an icon with a label under it. */
#include <windows.h>
#include <ole2.h>
#include <shellapi.h>

#include "classes.h"

#define MARGIN 4

/* The icon on white, as the bits a metafile records. */
static BOOL record_icon(HDC metafile, HICON icon, int left, int width, int height)
{
	BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), width, height, 1, 32, BI_RGB}};
	const RECT whole = {0, 0, width, height};
	void *bits;
	HDC dc = CreateCompatibleDC(NULL);
	HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	if (bitmap) {
		HGDIOBJ before = SelectObject(dc, bitmap);
		FillRect(dc, &whole, GetStockObject(WHITE_BRUSH));
		DrawIconEx(dc, 0, 0, icon, width, height, 0, NULL, DI_NORMAL);
		GdiFlush();
		SelectObject(dc, before);
		StretchDIBits(metafile, left, 0, width, height, 0, 0, width, height, bits, &info, DIB_RGB_COLORS, SRCCOPY);
		DeleteObject(bitmap);
	}
	DeleteDC(dc);
	return bitmap != NULL;
}

/* A metafile has comments that say where the icon ends and which one it is, for the document that takes it apart again. */
static void comment(HDC metafile, const char *text)
{
	Escape(metafile, MFCOMMENT, lstrlenA(text) + 1, text, NULL);
}

HGLOBAL WINAPI OleMetafilePictFromIconAndLabel(HICON icon, LPOLESTR label, LPOLESTR source, UINT index)
{
	const int width = GetSystemMetrics(SM_CXICON), height = GetSystemMetrics(SM_CYICON);
	char narrow[MAX_PATH], number[16];
	LOGFONTW shape;
	SIZE text = {0, 0};
	if (!icon)
		return NULL;
	HDC screen = GetDC(NULL);
	const int across = GetDeviceCaps(screen, LOGPIXELSX), down = GetDeviceCaps(screen, LOGPIXELSY);
	SystemParametersInfoW(SPI_GETICONTITLELOGFONT, sizeof shape, &shape, 0);
	HFONT font = CreateFontIndirectW(&shape);
	HGDIOBJ before = SelectObject(screen, font);
	if (label && *label)
		GetTextExtentPoint32W(screen, label, lstrlenW(label), &text);
	SelectObject(screen, before);
	ReleaseDC(NULL, screen);
	const int whole_width = text.cx > width ? text.cx : width, whole_height = height + (text.cy ? text.cy + MARGIN : 0);
	HDC metafile = CreateMetaFileW(NULL);
	if (!metafile) {
		DeleteObject(font);
		return NULL;
	}
	SetWindowOrgEx(metafile, 0, 0, NULL);
	SetWindowExtEx(metafile, whole_width, whole_height, NULL);
	record_icon(metafile, icon, (whole_width - width) / 2, width, height);
	comment(metafile, "IconOnly");
	if (text.cy) {
		before = SelectObject(metafile, font);
		SetBkMode(metafile, TRANSPARENT);
		ExtTextOutW(metafile, (whole_width - text.cx) / 2, height + MARGIN, 0, NULL, label, (UINT)lstrlenW(label), NULL);
		SelectObject(metafile, before);
	}
	if (source && WideCharToMultiByte(CP_ACP, 0, source, -1, narrow, sizeof narrow, NULL, NULL)) {
		comment(metafile, narrow);
		wsprintfA(number, "%u", index);
		comment(metafile, number);
	}
	HMETAFILE closed = CloseMetaFile(metafile);
	DeleteObject(font);
	HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, sizeof(METAFILEPICT));
	METAFILEPICT *picture = memory ? GlobalLock(memory) : NULL;
	if (!picture || !closed) {
		if (memory)
			GlobalFree(memory);
		DeleteMetaFile(closed);
		return NULL;
	}
	picture->mm = MM_ANISOTROPIC;
	picture->xExt = MulDiv(whole_width, 2540, across);
	picture->yExt = MulDiv(whole_height, 2540, down);
	picture->hMF = closed;
	GlobalUnlock(memory);
	return memory;
}
