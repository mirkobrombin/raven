/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The clipboard as windows, threads and processes share it: who may do what with it, the messages its changes send, the numbers they count up,
 * formats that are rendered when somebody asks, and those the system makes of others. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "clipboard_share_answers.inc"
#endif

static HWND first, second;
static BOOL render, quiet;
static DWORD base;
static UINT (WINAPI *updated_formats)(UINT *, UINT, UINT *);

/* What went wrong, without what is only there on some versions. */
static DWORD error(void)
{
	const DWORD code = GetLastError();
	return code == 0xdeadbeef ? 1 : code;
}

static HGLOBAL memory(UINT flags, const void *bytes, UINT size)
{
	const HGLOBAL block = GlobalAlloc(flags, size);
	BYTE *const to = GlobalLock(block);
	for (UINT index = 0; index < size; ++index)
		to[index] = ((const BYTE *)bytes)[index];
	GlobalUnlock(block);
	return block;
}

static HGLOBAL narrow_text(void) { return memory(GMEM_MOVEABLE, "caf\xe9\0abcde", 10); }
static HGLOBAL wide_text(void) { return memory(GMEM_MOVEABLE, L"caf\xe9\x03b1\0xyz", 20); }

static const char *window_name(HWND window)
{
	return !window ? "none" : window == first ? "first" : window == second ? "second" : window == GetDesktopWindow() ? "desktop" : "other";
}

static void state(const char *when)
{
	const HWND owner = GetClipboardOwner(), opener = GetOpenClipboardWindow(), viewer = GetClipboardViewer();
	const DWORD now = GetClipboardSequenceNumber();
	note("%s", when);
	note(": owner %s", window_name(owner));
	note(" open %s", window_name(opener));
	note(" viewer %s", window_name(viewer));
	note(" formats %d", CountClipboardFormats());
	note(" changes %d", now - base);
	note("\n");
	base = now;
}

static LRESULT WINAPI procedure(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	const DWORD from = InSendMessageEx(NULL);
	switch (message) {
	case WM_RENDERFORMAT:
		if (quiet)
			break;
		note("  %s", window_name(window));
		note(" renders %d", (int)wide);
		note(" from %x", from);
		note(" changes %d", GetClipboardSequenceNumber() - base);
		note("\n");
		if (render) {
			const HANDLE given = wide == CF_UNICODETEXT ? wide_text() : narrow_text();
			note("  given %d", SetClipboardData((UINT)wide, given) == given);
			note(" changes %d\n", GetClipboardSequenceNumber() - base);
		}
		return 0;
	case WM_RENDERALLFORMATS:
		note("  %s", window_name(window));
		note(" renders all from %x", from);
		state("");
		return 0;
	case WM_DESTROYCLIPBOARD:
		note("  %s", window_name(window));
		note(" destroys from %x", from);
		state("");
		return 0;
	case WM_DRAWCLIPBOARD:
		note("  %s", window_name(window));
		note(" draws from %x", from);
		note(" %s", window_name((HWND)wide));
		note(" %x\n", (UINT)lengthy);
		return 0;
	case WM_CHANGECBCHAIN:
		note("  %s", window_name(window));
		note(" chain from %x", from);
		note(" %s", window_name((HWND)wide));
		note(" %s\n", window_name((HWND)lengthy));
		return 0;
	case WM_CLIPBOARDUPDATE:
		note("  %s", window_name(window));
		note(" update from %x", from);
		note("\n");
		return 0;
	case WM_DESTROY:
		note("  %s ends", window_name(window));
		state("");
		return 0;
	}
	return DefWindowProcW(window, message, wide, lengthy);
}

static void turn(void)
{
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
		DispatchMessageW(&message);
}

/* Other programs of the desktop look at the clipboard for moments. */
static BOOL opened(HWND window)
{
	for (int tries = 0; tries < 100; ++tries) {
		SetLastError(0xdeadbeef);
		if (OpenClipboard(window))
			return TRUE;
		Sleep(10);
	}
	return FALSE;
}

static HWND made(const WCHAR *name) { return CreateWindowExW(0, L"RavenClips", name, WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL); }

static void formats(const char *when)
{
	UINT format = 0;
	note("%s:", when);
	do {
		SetLastError(0xdeadbeef);
		format = EnumClipboardFormats(format);
		note(" %x", format);
	} while (format);
	note(" error %d\n", error());
}

/* What there is of a format. */
static void show(UINT format)
{
	SetLastError(0xdeadbeef);
	const HANDLE handle = GetClipboardData(format);
	note(" format %x", format);
	if (!handle) {
		note(" nothing error %d\n", error());
		return;
	}
	switch (format) {
	case CF_BITMAP: {
		BITMAP shape = {0};
		GetObjectW(handle, sizeof shape, &shape);
		note(" bitmap %d %d %d\n", shape.bmWidth, shape.bmHeight, shape.bmBitsPixel);
		return;
	}
	case CF_PALETTE: {
		PALETTEENTRY entry[2] = {{0}};
		note(" palette %d", GetPaletteEntries(handle, 0, 2, entry));
		note(" %d %d %d\n", entry[0].peRed, entry[0].peGreen, entry[0].peBlue);
		return;
	}
	case CF_ENHMETAFILE: note(" enhanced %d\n", GetObjectType(handle)); return;
	}
	const BYTE *const bytes = GlobalLock(handle);
	const UINT size = (UINT)GlobalSize(handle);
	note(" size %d", size);
	if (format == CF_METAFILEPICT) {
		const METAFILEPICT *const picture = (const METAFILEPICT *)bytes;
		note(" mode %d %d %d", picture->mm, picture->xExt, picture->yExt);
		note(" type %d\n", GetObjectType(picture->hMF));
	} else {
		for (UINT index = 0; index < size && index < 200; ++index)
			note(" %02x", bytes[index]);
		note("\n");
	}
	GlobalUnlock(handle);
}

static void show_all(const char *when)
{
	formats(when);
	for (UINT format = EnumClipboardFormats(0); format; format = EnumClipboardFormats(format))
		show(format);
}

static DWORD WINAPI on_thread(void *what)
{
	switch ((int)(INT_PTR)what) {
	case 0:
		SetLastError(0xdeadbeef);
		note(" thread empties %d", EmptyClipboard());
		note(" error %d", error());
		SetLastError(0xdeadbeef);
		note(" closes %d", CloseClipboard());
		note(" error %d", error());
		SetLastError(0xdeadbeef);
		note(" lists %d", EnumClipboardFormats(0));
		note(" error %d", error());
		SetLastError(0xdeadbeef);
		note(" takes %d", GetClipboardData(CF_TEXT) != NULL);
		note(" error %d", error());
		SetLastError(0xdeadbeef);
		note(" puts %d", SetClipboardData(CF_TEXT, narrow_text()) != NULL);
		note(" error %d\n", error());
		break;
	case 1:
		SetLastError(0xdeadbeef);
		note(" thread opens for first %d", OpenClipboard(first));
		note(" error %d", error());
		SetLastError(0xdeadbeef);
		note(" for second %d", OpenClipboard(second));
		note(" error %d", error());
		SetLastError(0xdeadbeef);
		note(" for none %d", OpenClipboard(NULL));
		note(" error %d\n", error());
		break;
	case 2:
		note(" thread opens %d", opened(NULL));
		note(" empties %d", EmptyClipboard());
		note(" puts %d and ends\n", SetClipboardData(CF_TEXT, narrow_text()) != NULL);
		break;
	case 3:
		note(" thread takes %d", opened(NULL));
		show(CF_UNICODETEXT);
		note(" thread closes %d\n", CloseClipboard());
		break;
	}
	return 0;
}
