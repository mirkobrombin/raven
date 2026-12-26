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

static void run_thread(int what)
{
	const HANDLE thread = CreateThread(NULL, 0, on_thread, (void *)(INT_PTR)what, 0, NULL);
	while (MsgWaitForMultipleObjects(1, &thread, FALSE, 5000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
		turn();
	CloseHandle(thread);
}

static void run_child(const WCHAR *what)
{
	WCHAR path[MAX_PATH], line[MAX_PATH + 20];
	STARTUPINFOW start = {sizeof start};
	PROCESS_INFORMATION child;
	DWORD code = 99;
	GetModuleFileNameW(NULL, path, MAX_PATH);
	wsprintfW(line, L"\"%s\" %s", path, what);
	if (!CreateProcessW(path, line, NULL, NULL, FALSE, 0, NULL, NULL, &start, &child)) {
		note("no child %d\n", GetLastError());
		return;
	}
	while (MsgWaitForMultipleObjects(1, &child.hProcess, FALSE, 15000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
		turn();
	GetExitCodeProcess(child.hProcess, &code);
	note(" child answers %x\n", code);
	CloseHandle(child.hThread);
	CloseHandle(child.hProcess);
}

/* The other process: its answers are the bits of its exit code. */
static UINT as_child(const WCHAR *what)
{
	UINT code = 0;
	switch (*what) {
	case 't': {
		/* Text that another process has, rendered for this one. */
		if (!opened(NULL))
			return 0x100;
		const WCHAR *const text = GetClipboardData(CF_UNICODETEXT);
		if (text)
			code = 1 | (GlobalSize((HGLOBAL)text) == 20) << 1 | (text[3] == 0xe9 && text[4] == 0x3b1) << 2;
		const char *const narrow = GetClipboardData(CF_TEXT);
		if (narrow)
			code |= 8 | (GlobalSize((HGLOBAL)narrow) == 10) << 4 | (narrow[4] == '?') << 5;
		code |= (GetClipboardOwner() != NULL) << 6 | (CountClipboardFormats() == 4) << 7;
		CloseClipboard();
		return code;
	}
	case 'g':
		/* Takes it over and leaves something of its own there. */
		code = opened(NULL);
		code |= EmptyClipboard() << 1 | (SetClipboardData(CF_TEXT, narrow_text()) != NULL) << 2;
		return code;
	case 'p':
		/* Puts something on a clipboard that somebody else has open. */
		SetLastError(0);
		code = SetClipboardData(CF_TEXT, narrow_text()) != NULL;
		return code | GetLastError() << 4;
	case 'b': {
		BITMAP shape = {0};
		PALETTEENTRY entry = {0};
		code = opened(NULL);
		const HANDLE bitmap = GetClipboardData(CF_BITMAP), palette = GetClipboardData(CF_PALETTE), enhanced = GetClipboardData(CF_ENHMETAFILE);
		const METAFILEPICT *const picture = GetClipboardData(CF_METAFILEPICT);
		if (bitmap && GetObjectW(bitmap, sizeof shape, &shape))
			code |= (shape.bmWidth == 13) << 1 | (shape.bmHeight == 17) << 2 | (shape.bmBitsPixel == 1) << 3;
		if (palette && GetPaletteEntries(palette, 0, 1, &entry))
			code |= (entry.peRed == 0x12) << 4;
		code |= (GetObjectType(enhanced) == OBJ_ENHMETAFILE) << 5 | (picture && GetObjectType(picture->hMF) == OBJ_METAFILE) << 6;
		CloseClipboard();
		return code;
	}
	}
	return 0x1000;
}

static void ownership(void)
{
	state("start");
	SetLastError(0xdeadbeef);
	note("close unopened %d", CloseClipboard());
	note(" error %d", error());
	SetLastError(0xdeadbeef);
	note(" empty %d", EmptyClipboard());
	note(" error %d", error());
	SetLastError(0xdeadbeef);
	note(" put %d", SetClipboardData(CF_TEXT, narrow_text()) != NULL);
	note(" error %d", error());
	SetLastError(0xdeadbeef);
	note(" open for a wrong window %d", OpenClipboard((HWND)0xdead));
	note(" error %d\n", error());
	note("open for first %d\n", opened(first));
	state("opened");
	SetLastError(0xdeadbeef);
	note("for second %d", OpenClipboard(second));
	note(" error %d", error());
	note(" for first again %d", OpenClipboard(first));
	SetLastError(0xdeadbeef);
	note(" for none %d", OpenClipboard(NULL));
	note(" error %d\n", error());
	run_thread(0);
	state("after the thread");
	note("empty %d\n", EmptyClipboard());
	state("emptied");
	note("empty again %d\n", EmptyClipboard());
	state("emptied again");
	run_thread(0);
	state("thread's text");
	run_child(L"p");
	state("child's text");
	show(CF_TEXT);
	run_thread(1);
	state("after a thread that opened it");
	SetLastError(0xdeadbeef);
	note("close %d", CloseClipboard());
	note(" error %d\n", error());
	note("open for none %d\n", opened(NULL));
	run_thread(1);
	state("after a thread at none's");
	SetLastError(0xdeadbeef);
	note("close %d", CloseClipboard());
	note(" error %d\n", error());
	run_thread(2);
	state("after a thread that never closed");
	note("open for the desktop %d", opened(GetDesktopWindow()));
	note(" empty %d\n", EmptyClipboard());
	state("desktop's");
	note("put %d", SetClipboardData(0, narrow_text()) != NULL);
	note(" error %d", error());
	note(" odd %d", SetClipboardData(0x123456, narrow_text()) != NULL);
	note(" odder %d", SetClipboardData(0xffff8765, narrow_text()) != NULL);
	note(" none %d\n", SetClipboardData(CF_WAVE, NULL) != NULL);
	formats("odd formats");
	note("there %d", IsClipboardFormatAvailable(0x123456));
	note(" %d", IsClipboardFormatAvailable(0x8765));
	note(" %d", IsClipboardFormatAvailable(0));
	note("\n");
	note("close %d\n", CloseClipboard());
}

static void messages(void)
{
	turn();
	note("viewer before %s\n", window_name(SetClipboardViewer(first)));
	state("viewer");
	note("viewer before %s\n", window_name(SetClipboardViewer(second)));
	SetLastError(0xdeadbeef);
	note("wrong viewer %d", SetClipboardViewer((HWND)0xdead) != NULL);
	note(" error %d\n", error());
	SetLastError(0xdeadbeef);
	note("wrong chain %d", ChangeClipboardChain((HWND)0xdead, NULL));
	note(" error %d", error());
	SetLastError(0xdeadbeef);
	note(" %d", ChangeClipboardChain(first, (HWND)0xdead));
	note(" error %d\n", error());
	note("chain %d\n", ChangeClipboardChain(first, NULL));
	note("chain %d\n", ChangeClipboardChain(second, first));
	state("chained");
	note("listen %d", AddClipboardFormatListener(first));
	SetLastError(0xdeadbeef);
	note(" again %d", AddClipboardFormatListener(first));
	note(" error %d", error());
	SetLastError(0xdeadbeef);
	note(" wrong %d", AddClipboardFormatListener((HWND)0xdead));
	note(" error %d\n", error());
	SetLastError(0xdeadbeef);
	note("stop another %d", RemoveClipboardFormatListener(second));
	note(" error %d", error());
	SetLastError(0xdeadbeef);
	note(" wrong %d", RemoveClipboardFormatListener((HWND)0xdead));
	note(" error %d\n", error());
	note("open %d", opened(second));
	note(" empty %d", EmptyClipboard());
	note("\n");
	turn();
	state("emptied");
	note("put %d\n", SetClipboardData(CF_TEXT, narrow_text()) != NULL);
	state("put");
	SetClipboardData(CF_UNICODETEXT, NULL);
	state("promised");
	SetClipboardData(CF_UNICODETEXT, NULL);
	state("promised again");
	turn();
	note("close %d\n", CloseClipboard());
	turn();
	state("closed");
	note("open %d", opened(second));
	note(" close %d", CloseClipboard());
	note("\n");
	turn();
	state("opened for nothing");
	note("open %d\n", opened(first));
	show(CF_UNICODETEXT);
	show(CF_UNICODETEXT);
	render = TRUE;
	show(CF_UNICODETEXT);
	state("rendered");
	show_all("all");
	note("add %d\n", SetClipboardData(CF_WAVE, narrow_text()) != NULL);
	note("close %d\n", CloseClipboard());
	turn();
	state("added");
	note("open %d", opened(first));
	note(" empty %d", EmptyClipboard());
	SetClipboardData(CF_UNICODETEXT, NULL);
	note(" close %d\n", CloseClipboard());
	turn();
	state("promised");
	run_thread(3);
	state("a thread took it");
	note("open %d", opened(first));
	note(" empty %d", EmptyClipboard());
	SetClipboardData(CF_UNICODETEXT, NULL);
	note(" close %d\n", CloseClipboard());
	turn();
	run_child(L"t");
	turn();
	state("a child took it");
	run_child(L"g");
	turn();
	state("a child put its own");
	note("open %d\n", opened(NULL));
	show_all("child's");
	note("close %d\n", CloseClipboard());
	render = FALSE;
}

static void updates(void)
{
	UINT list[8], count = 77;
	note("open %d", opened(NULL));
	note(" empty %d", EmptyClipboard());
	note("\n");
	SetLastError(0xdeadbeef);
	note("updated %d", updated_formats(NULL, 0, &count));
	note(" %d", count);
	note(" error %d", error());
	SetLastError(0xdeadbeef);
	note(" uncounted %d", updated_formats(list, 8, NULL));
	note(" error %d\n", error());
	SetClipboardData(CF_UNICODETEXT, wide_text());
	SetClipboardData(CF_TEXT, narrow_text());
	CloseClipboard();
	for (int room = 0; room <= 8; room += 2) {
		for (int index = 0; index < 8; ++index)
			list[index] = 0;
		SetLastError(0xdeadbeef);
		note("room %d", room);
		note(": %d", updated_formats(list, room, &count));
		note(" %d", count);
		note(" error %d", error());
		note(" %x %x %x %x\n", list[0], list[1], list[2], list[3]);
	}
	SetLastError(0xdeadbeef);
	note("nowhere %d", updated_formats(NULL, 8, &count));
	note(" %d", count);
	note(" error %d", error());
	note("\n");
}

static HGLOBAL picture(BOOL fifth, int depth, BOOL top_down)
{
	BYTE bytes[sizeof(BITMAPV5HEADER) + 8 + 3 * 8] = {0};
	BITMAPV5HEADER *const header = (BITMAPV5HEADER *)bytes;
	const UINT length = fifth ? sizeof(*header) : sizeof(BITMAPINFOHEADER), colours = depth == 1 ? 8 : 0, stride = (2 * depth + 31) / 32 * 4;
	header->bV5Size = length;
	header->bV5Width = 2;
	header->bV5Height = top_down ? -3 : 3;
	header->bV5Planes = 1;
	header->bV5BitCount = (WORD)depth;
	if (fifth) {
		header->bV5RedMask = 0xff0000;
		header->bV5GreenMask = 0xff00;
		header->bV5BlueMask = 0xff;
		header->bV5AlphaMask = 0xff000000;
		header->bV5CSType = LCS_sRGB;
	}
	for (UINT index = 0; index < colours + stride * 3; ++index)
		bytes[length + index] = (BYTE)(index * 7 + 1);
	return memory(GMEM_MOVEABLE, bytes, length + colours + stride * 3);
}

static HENHMETAFILE enhanced(void)
{
	const RECT frame = {0, 0, 1000, 2000};
	const HDC device = CreateEnhMetaFileW(NULL, NULL, &frame, NULL);
	Rectangle(device, 1, 2, 10, 20);
	return CloseEnhMetaFile(device);
}

static HGLOBAL old_metafile(void)
{
	const HDC device = CreateMetaFileW(NULL);
	METAFILEPICT picture = {MM_ANISOTROPIC, 100, 200, NULL};
	Rectangle(device, 1, 2, 10, 20);
	picture.hMF = CloseMetaFile(device);
	return memory(GMEM_MOVEABLE, &picture, sizeof picture);
}

static void made_formats(void)
{
	static const struct { const char *name; UINT format; int what; } puts[] = {{"text", CF_TEXT, 0}, {"oem", CF_OEMTEXT, 0}, {"wide", CF_UNICODETEXT, 1},
		{"dib 32", CF_DIB, 2}, {"dib 24", CF_DIB, 3}, {"dib 1", CF_DIB, 4}, {"dib down", CF_DIB, 5}, {"dib 5", CF_DIBV5, 6}, {"enhanced", CF_ENHMETAFILE, 7},
		{"picture", CF_METAFILEPICT, 8}};
	quiet = TRUE;
	for (int index = 0; index < (int)ARRAYSIZE(puts); ++index) {
		HANDLE given = NULL;
		switch (puts[index].what) {
		case 0: given = narrow_text(); break;
		case 1: given = wide_text(); break;
		case 2: given = picture(FALSE, 32, FALSE); break;
		case 3: given = picture(FALSE, 24, FALSE); break;
		case 4: given = picture(FALSE, 1, FALSE); break;
		case 5: given = picture(FALSE, 32, TRUE); break;
		case 6: given = picture(TRUE, 32, FALSE); break;
		case 7: given = enhanced(); break;
		case 8: given = old_metafile(); break;
		}
		opened(NULL);
		EmptyClipboard();
		note("%s", puts[index].name);
		note(" put %d", SetClipboardData(puts[index].format, given) == given);
		note(" count %d", CountClipboardFormats());
		CloseClipboard();
		note(" closed %d\n", CountClipboardFormats());
		opened(NULL);
		show_all(puts[index].name);
		CloseClipboard();
	}
	/* Text of odd lengths, and a language that comes with it. */
	static const struct { UINT format; int length; } odd[] = {{CF_TEXT, 1}, {CF_TEXT, 3}, {CF_UNICODETEXT, 2}, {CF_UNICODETEXT, 3}, {CF_UNICODETEXT, 5}, {CF_UNICODETEXT, 6}};
	for (int index = 0; index < (int)ARRAYSIZE(odd); ++index) {
		opened(NULL);
		EmptyClipboard();
		SetLastError(0xdeadbeef);
		const HANDLE given = memory(GMEM_FIXED, "ab\0cdefgh", odd[index].length);
		note("%x", odd[index].format);
		note(" of %d", odd[index].length);
		note(" bytes: %d", SetClipboardData(odd[index].format, given) == given);
		note(" error %d\n", error());
		CloseClipboard();
		opened(NULL);
		show_all("odd");
		CloseClipboard();
	}
	const LCID greek = MAKELCID(MAKELANGID(LANG_GREEK, SUBLANG_DEFAULT), SORT_DEFAULT);
	opened(NULL);
	EmptyClipboard();
	SetClipboardData(CF_UNICODETEXT, wide_text());
	SetClipboardData(CF_LOCALE, memory(GMEM_MOVEABLE, &greek, sizeof greek));
	CloseClipboard();
	opened(NULL);
	show_all("greek");
	CloseClipboard();
	quiet = FALSE;
}

static BOOL there(HANDLE handle)
{
	void *const at = GlobalLock(handle);
	if (at)
		GlobalUnlock(handle);
	return at != NULL;
}

static void handles(void)
{
	static const LOGPALETTE colours = {0x300, 1, {{0x12, 0x34, 0x56, 0}}};
	for (int round = 0; round < 2; ++round) {
		const HWND window = round ? first : NULL;
		const HGLOBAL text = narrow_text(), other = narrow_text();
		const HBITMAP bitmap = CreateBitmap(13, 17, 1, 1, NULL);
		const HPALETTE palette = CreatePalette(&colours);
		opened(window);
		EmptyClipboard();
		note("for %s", window_name(window));
		note(": text %d", SetClipboardData(CF_TEXT, text) == text);
		note(" again %d", SetClipboardData(CF_TEXT, other) == other);
		note(" the first is gone %d", !GlobalSize(text));
		note(" bitmap %d", SetClipboardData(CF_BITMAP, bitmap) == bitmap);
		note(" palette %d", SetClipboardData(CF_PALETTE, palette) == palette);
		note(" enhanced %d", SetClipboardData(CF_ENHMETAFILE, enhanced()) != NULL);
		note(" picture %d\n", SetClipboardData(CF_METAFILEPICT, old_metafile()) != NULL);
		note("same %d", GetClipboardData(CF_TEXT) == other);
		note(" %d", GetClipboardData(CF_BITMAP) == bitmap);
		note(" %d", GetClipboardData(CF_PALETTE) == palette);
		note("\n");
		note("deleted %d", DeleteObject(bitmap));
		note(" still a bitmap %d\n", GetObjectType(GetClipboardData(CF_BITMAP)) == OBJ_BITMAP);
		CloseClipboard();
		note("closed: there %d\n", there(other));
		run_child(L"b");
		opened(window);
		note("opened: same %d", GetClipboardData(CF_TEXT) == other);
		note(" %d", GetClipboardData(CF_BITMAP) == bitmap);
		note("\n");
		show(CF_TEXT);
		show(CF_OEMTEXT);
		show(CF_PALETTE);
		EmptyClipboard();
		note("emptied: gone %d\n", !GlobalSize(other));
		CloseClipboard();
	}
}

static void ends(void)
{
	turn();
	opened(first);
	EmptyClipboard();
	SetClipboardData(CF_UNICODETEXT, NULL);
	SetClipboardData(CF_WAVE, narrow_text());
	SetClipboardViewer(first);
	state("before the end");
	DestroyWindow(first);
	first = NULL;
	turn();
	state("after the end");
	SetLastError(0xdeadbeef);
	note("close %d", CloseClipboard());
	note(" error %d\n", error());
	opened(second);
	EmptyClipboard();
	SetClipboardData(CF_UNICODETEXT, NULL);
	CloseClipboard();
	turn();
	opened(NULL);
	formats("promised");
	note("ending\n");
	DestroyWindow(second);
	second = NULL;
	state("ended");
	formats("left");
	show(CF_TEXT);
	EmptyClipboard();
	CloseClipboard();
	state("last");
}

static void names(void)
{
	WCHAR name[32] = L"";
	const UINT format = RegisterClipboardFormatW(L"Raven Clip Format");
	note("same %d", RegisterClipboardFormatW(L"RAVEN clip FORMAT") == format);
	note(" narrow %d", RegisterClipboardFormatA("raven clip format") == format);
	note(" length %d", GetClipboardFormatNameW(format, name, ARRAYSIZE(name)));
	note(" [%S]", name);
	note(" short %d", GetClipboardFormatNameW(format, name, 6));
	note(" [%S]\n", name);
	note("numbers %x", RegisterClipboardFormatW(L"#1234"));
	note(" %x", RegisterClipboardFormatW(L"#49151"));
	note(" named %d\n", RegisterClipboardFormatW(L"#12x") >= 0xc000);
	SetLastError(0xdeadbeef);
	note("unknown %d", GetClipboardFormatNameW(CF_TEXT, name, ARRAYSIZE(name)));
	note(" error %d", error());
	SetLastError(0xdeadbeef);
	note(" empty %d", RegisterClipboardFormatW(L""));
	note(" error %d\n", error());
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	const WCHAR *line = GetCommandLineW();
	WNDCLASSW kind = {0};
	if (*line == '"') {
		for (++line; *line && *line != '"'; ++line)
			;
		if (*line)
			++line;
	} else
		while (*line && *line != ' ')
			++line;
	while (*line == ' ')
		++line;
	if (*line)
		ExitProcess(as_child(line));
	updated_formats = (void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetUpdatedClipboardFormats");
	kind.lpfnWndProc = procedure;
	kind.lpszClassName = L"RavenClips";
	kind.hInstance = GetModuleHandleW(NULL);
	RegisterClassW(&kind);
	if (opened(NULL)) {
		EmptyClipboard();
		CloseClipboard();
	}
	base = GetClipboardSequenceNumber();
	names();
	first = made(L"first");
	second = made(L"second");
	ownership();
	messages();
	updates();
	made_formats();
	handles();
	ends();
	measured_end();
	return 0;
}
