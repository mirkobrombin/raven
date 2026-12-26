/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Windows whose procedures take narrow characters beside those that take wide ones: what each procedure sees of the messages that carry text,
 * sent, posted, called and created through the functions of either kind, and what the functions answer of the procedures themselves. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "ansi_windows_answers.inc"
#endif

static const WCHAR wide_text[] = L"\x00e9t\x00e9 \x20ac";
static const char narrow_text[] = "\xe9t\xe9 \x80";
/* What the message under test was given, to see whether the procedure gets the same. */
static LPARAM given;
static BOOL watching;
static BYTE block[400];

static void show_bytes(const void *bytes, int size)
{
	for (int index = 0; index < size; ++index)
		note("%02x", ((const BYTE *)bytes)[index]);
}

/* The first bytes of a text of either kind, up to its end. */
static void show_string(const void *pointer)
{
	const BYTE *const at = pointer;
	if (!pointer)
		note(" none");
	else if ((ULONG_PTR)pointer < 0x10000)
		note(" number %x", (UINT)(ULONG_PTR)pointer);
	else {
		note(" ");
		int size = 0;
		/* The texts here have an odd byte that is zero only when they are wide. */
		if (at[0] && !at[1])
			while (size < 40 && (at[size] || at[size + 1]))
				size += 2;
		else
			while (size < 40 && at[size])
				++size;
		show_bytes(at, size);
	}
}

static BOOL carries_text(UINT message)
{
	switch (message) {
	case WM_SETTEXT: case WM_SETTINGCHANGE: case WM_DEVMODECHANGE: case EM_REPLACESEL: case CB_ADDSTRING: case CB_INSERTSTRING: case CB_FINDSTRING: case CB_SELECTSTRING:
	case CB_FINDSTRINGEXACT: case CB_DIR: case LB_ADDSTRING: case LB_INSERTSTRING: case LB_FINDSTRING: case LB_SELECTSTRING: case LB_FINDSTRINGEXACT: case LB_DIR: case LB_ADDFILE:
		return TRUE;
	}
	return FALSE;
}

static LRESULT seen(const char *who, BOOL narrow, UINT message, WPARAM wide, LPARAM lengthy, BOOL *done)
{
	*done = FALSE;
	if (!watching)
		return 0;
	*done = TRUE;
	note(" %s", who);
	note(" %x", message);
	note(" %x", (UINT)wide);
	if (lengthy == given)
		note(" same");
	if (carries_text(message)) {
		show_string((const void *)lengthy);
		return 7;
	}
	switch (message) {
	case WM_GETTEXT: case CB_GETLBTEXT: case LB_GETTEXT: case WM_ASKCBFORMATNAME: case EM_GETLINE:
		if (message == EM_GETLINE)
			note(" room %x", *(const WORD *)lengthy);
		if (narrow) {
			CopyMemory((void *)lengthy, narrow_text, 6);
			return 5;
		}
		CopyMemory((void *)lengthy, wide_text, 12);
		return 5;
	case WM_GETTEXTLENGTH: case CB_GETLBTEXTLEN: case LB_GETTEXTLEN:
		return 5;
	case WM_MDICREATE: {
		const MDICREATESTRUCTA *const request = (const void *)lengthy;
		show_string(request->szClass);
		show_string(request->szTitle);
		return 9;
	}
	}
	if (lengthy != given)
		note(" %x", (UINT)lengthy);
	return 3;
}

static LRESULT WINAPI narrow_procedure(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	BOOL done;
	const LRESULT answer = seen("narrow", TRUE, message, wide, lengthy, &done);
	return done ? answer : DefWindowProcA(window, message, wide, lengthy);
}

static LRESULT WINAPI wide_procedure(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	BOOL done;
	const LRESULT answer = seen("wide", FALSE, message, wide, lengthy, &done);
	return done ? answer : DefWindowProcW(window, message, wide, lengthy);
}

static HWND make(const char *name, BOOL narrow)
{
	WCHAR class_name[40];
	MultiByteToWideChar(CP_ACP, 0, name, -1, class_name, 40);
	return narrow ? CreateWindowExA(0, name, "title", WS_POPUP, 0, 0, 100, 50, NULL, NULL, GetModuleHandleA(NULL), NULL) :
		CreateWindowExW(0, class_name, L"title", WS_POPUP, 0, 0, 100, 50, NULL, NULL, GetModuleHandleA(NULL), NULL);
}

static void one(HWND window, UINT message, WPARAM wide, int form)
{
	note(" |");
	for (int narrow = 0; narrow < 2; ++narrow) {
		for (UINT index = 0; index < sizeof block; ++index)
			block[index] = 0xcc;
		MDICREATESTRUCTA request = {(LPCSTR)(narrow ? (const void *)narrow_text : wide_text), (LPCSTR)(narrow ? (const void *)narrow_text : wide_text), NULL, 1, 2, 3, 4, 5, 6};
		given = form == 1 ? (LPARAM)(narrow ? (const void *)narrow_text : wide_text) : form == 2 ? (LPARAM)block : form == 3 ? (LPARAM)&request : form == 4 ? 0 : 0x12345;
		if (message == EM_GETLINE)
			*(WORD *)block = 20;
		watching = TRUE;
		const LRESULT answer = narrow ? SendMessageA(window, message, wide, given) : SendMessageW(window, message, wide, given);
		watching = FALSE;
		note(" = %d", (int)answer);
		if (form == 2) {
			note(" got ");
			show_bytes(block, 14);
		}
		note(";");
	}
}

/* Every message to a window of each kind, through the wide function first. */
static void messages(HWND narrow, HWND wide)
{
	static const struct { USHORT message, value, form; } cases[] = {{WM_SETTEXT, 0, 1}, {WM_SETTEXT, 0, 4}, {WM_GETTEXT, 20, 2}, {WM_GETTEXT, 3, 2}, {WM_GETTEXT, 0, 2}, {WM_GETTEXTLENGTH, 0, 0},
		{WM_CHAR, 0x41, 0}, {WM_CHAR, 0xe9, 0}, {WM_CHAR, 0x80, 0}, {WM_CHAR, 0x20ac, 0}, {WM_CHAR, 0x3b1, 0}, {WM_SYSCHAR, 0x20ac, 0}, {WM_DEADCHAR, 0x20ac, 0}, {WM_SYSDEADCHAR, 0x20ac, 0},
		{WM_UNICHAR, 0x20ac, 0}, {WM_IME_CHAR, 0x20ac, 0}, {WM_IME_CHAR, 0xe9, 0}, {WM_MENUCHAR, 0x20ac, 0}, {WM_CHARTOITEM, 0x20ac, 0}, {EM_SETPASSWORDCHAR, 0x20ac, 0}, {WM_KEYDOWN, 0xac, 0},
		{WM_SETTINGCHANGE, 0, 1}, {WM_SETTINGCHANGE, 0, 4}, {WM_DEVMODECHANGE, 0, 1}, {WM_ASKCBFORMATNAME, 20, 2}, {WM_MDICREATE, 0, 3}, {EM_REPLACESEL, 1, 1}, {EM_GETLINE, 2, 2},
		{CB_ADDSTRING, 0, 1}, {CB_INSERTSTRING, 3, 1}, {CB_FINDSTRING, 3, 1}, {CB_SELECTSTRING, 3, 1}, {CB_FINDSTRINGEXACT, 3, 1}, {CB_DIR, 0, 1}, {CB_GETLBTEXT, 1, 2}, {CB_GETLBTEXTLEN, 1, 0},
		{LB_ADDSTRING, 0, 1}, {LB_INSERTSTRING, 3, 1}, {LB_FINDSTRING, 3, 1}, {LB_SELECTSTRING, 3, 1}, {LB_FINDSTRINGEXACT, 3, 1}, {LB_DIR, 0, 1}, {LB_ADDFILE, 0, 1}, {LB_GETTEXT, 1, 2},
		{LB_GETTEXTLEN, 1, 0}, {WM_NOTIFYFORMAT, 5, 0}, {WM_USER + 5, 0x1234, 0}, {WM_COMMAND, 0x20ac, 0}, {0xc123, 0x20ac, 0}};
	for (UINT index = 0; index < ARRAYSIZE(cases); ++index) {
		note("message %x", cases[index].message);
		note(" %x:", cases[index].value);
		one(narrow, cases[index].message, cases[index].value, cases[index].form);
		one(wide, cases[index].message, cases[index].value, cases[index].form);
		note("\n");
	}
}

/* Characters that go through the queue. */
static void posts(HWND narrow, HWND wide)
{
	static const UINT characters[] = {0x41, 0xe9, 0x80, 0x20ac};
	for (UINT index = 0; index < ARRAYSIZE(characters); ++index)
		for (int way = 0; way < 16; ++way) {
			const HWND window = way & 1 ? narrow : wide;
			MSG message;
			given = 0x12345;
			note("post %x", characters[index]);
			note(" %d:", way);
			if (way & 2)
				PostMessageA(window, WM_CHAR, characters[index], given);
			else
				PostMessageW(window, WM_CHAR, characters[index], given);
			while (way & 4 ? PeekMessageA(&message, window, WM_CHAR, WM_CHAR, PM_REMOVE) : PeekMessageW(&message, window, WM_CHAR, WM_CHAR, PM_REMOVE)) {
				note(" %x", (UINT)message.wParam);
				watching = TRUE;
				if (way & 8)
					DispatchMessageA(&message);
				else
					DispatchMessageW(&message);
				watching = FALSE;
			}
			note("\n");
		}
}

/* A procedure's address: the one of the program's own it is, or something else. */
static int which(LONG_PTR procedure, LONG_PTR other)
{
	return !procedure ? 0 : procedure == (LONG_PTR)narrow_procedure ? 1 : procedure == (LONG_PTR)wide_procedure ? 2 : procedure == other ? 3 : 4;
}

static void through(LONG_PTR procedure, HWND window)
{
	given = (LPARAM)wide_text;
	watching = TRUE;
	note(" w:");
	CallWindowProcW((WNDPROC)procedure, window, WM_SETTEXT, 0, given);
	given = (LPARAM)narrow_text;
	note(" a:");
	CallWindowProcA((WNDPROC)procedure, window, WM_SETTEXT, 0, given);
	watching = FALSE;
}

static void procedures(void)
{
	for (int way = 0; way < 16; ++way) {
		const HWND window = make(way & 1 ? "RavenNarrow" : "RavenWide", way & 2);
		note("window %d: unicode", way);
		note(" %d", IsWindowUnicode(window));
		const LONG_PTR as_narrow = GetWindowLongPtrA(window, GWLP_WNDPROC), as_wide = GetWindowLongPtrW(window, GWLP_WNDPROC);
		note(" procedures %d", which(as_narrow, 0));
		note(" %d", which(as_wide, as_narrow));
		note(" class %d", which(GetClassLongPtrA(window, GCLP_WNDPROC), 0));
		note(" %d;", which(GetClassLongPtrW(window, GCLP_WNDPROC), 0));
		through(as_narrow, window);
		through(as_wide, window);
		/* Another procedure, given through either function. */
		const LONG_PTR fresh = way & 4 ? (LONG_PTR)narrow_procedure : (LONG_PTR)wide_procedure;
		const LONG_PTR previous = way & 8 ? SetWindowLongPtrA(window, GWLP_WNDPROC, fresh) : SetWindowLongPtrW(window, GWLP_WNDPROC, fresh);
		note("; set, was %d", which(previous, as_narrow));
		note(" unicode %d", IsWindowUnicode(window));
		note(" procedures %d", which(GetWindowLongPtrA(window, GWLP_WNDPROC), 0));
		note(" %d", which(GetWindowLongPtrW(window, GWLP_WNDPROC), 0));
		one(window, WM_SETTEXT, 0, 1);
		through(previous, window);
		/* What was there goes back through the same function. */
		if (way & 8)
			SetWindowLongPtrA(window, GWLP_WNDPROC, previous);
		else
			SetWindowLongPtrW(window, GWLP_WNDPROC, previous);
		note("; back, unicode %d", IsWindowUnicode(window));
		one(window, WM_SETTEXT, 0, 1);
		note("\n");
		DestroyWindow(window);
	}
}

static WNDPROC below;
static LRESULT WINAPI narrow_layer(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	if (watching && (message == WM_SETTEXT || message == WM_CHAR || message == WM_GETTEXT || message == LB_ADDSTRING)) {
		note(" layer %x", message);
		note(" %x", (UINT)wide);
		if (message == WM_SETTEXT || message == LB_ADDSTRING)
			show_string((const void *)lengthy);
	}
	return CallWindowProcA(below, window, message, wide, lengthy);
}

static LRESULT WINAPI wide_layer(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	if (watching && (message == WM_SETTEXT || message == WM_CHAR || message == WM_GETTEXT || message == LB_ADDSTRING)) {
		note(" layer %x", message);
		note(" %x", (UINT)wide);
		if (message == WM_SETTEXT || message == LB_ADDSTRING)
			show_string((const void *)lengthy);
	}
	return CallWindowProcW(below, window, message, wide, lengthy);
}

/* The system's own controls with a procedure of the program's above theirs. */
static void controls(void)
{
	static const char *const names[] = {"EDIT", "LISTBOX", "COMBOBOX", "STATIC", "BUTTON", "SCROLLBAR"};
	for (UINT index = 0; index < ARRAYSIZE(names); ++index)
		for (int way = 0; way < 4; ++way) {
			const HWND window = make(names[index], way & 1);
			note("%s", names[index]);
			note(" %d: unicode", way);
			note(" %d", IsWindowUnicode(window));
			WNDCLASSA described = {0};
			note(" class %d", GetClassInfoA(NULL, names[index], &described) != 0);
			note(" %d", (LONG_PTR)described.lpfnWndProc == GetWindowLongPtrA(window, GWLP_WNDPROC));
			note(" %d", GetWindowLongPtrW(window, GWLP_WNDPROC) == GetWindowLongPtrA(window, GWLP_WNDPROC));
			below = (WNDPROC)(way & 2 ? SetWindowLongPtrA(window, GWLP_WNDPROC, (LONG_PTR)narrow_layer) : SetWindowLongPtrW(window, GWLP_WNDPROC, (LONG_PTR)wide_layer));
			note(" now %d:", IsWindowUnicode(window));
			watching = TRUE;
			SetWindowTextW(window, wide_text);
			SetWindowTextA(window, narrow_text);
			if (index == 0) {
				SendMessageW(window, WM_CHAR, 0x20ac, 0);
				SendMessageA(window, WM_CHAR, 0x80, 0);
			}
			if (index == 1) {
				SendMessageW(window, LB_ADDSTRING, 0, (LPARAM)wide_text);
				SendMessageA(window, LB_ADDSTRING, 0, (LPARAM)narrow_text);
			}
			WCHAR text[40] = {0};
			char small[40] = {0};
			note(" text %d", GetWindowTextW(window, text, 40));
			show_string(text);
			note(" %d", GetWindowTextA(window, small, 40));
			show_string(small);
			note(" %d", GetWindowTextLengthW(window));
			note(" %d", GetWindowTextLengthA(window));
			watching = FALSE;
			if (index == 1) {
				SendMessageW(window, LB_GETTEXT, 1, (LPARAM)text);
				SendMessageA(window, LB_GETTEXT, 0, (LPARAM)small);
				show_string(text);
				show_string(small);
			}
			note("\n");
			DestroyWindow(window);
		}
}

static LRESULT WINAPI narrow_birth(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	if (message == WM_NCCREATE || message == WM_CREATE) {
		const CREATESTRUCTA *const made = (const void *)lengthy;
		note(" narrow %x", message);
		show_string(made->lpszName);
		show_string(made->lpszClass);
		note(" %x", (UINT)(ULONG_PTR)made->lpCreateParams);
	}
	return DefWindowProcA(window, message, wide, lengthy);
}

static LRESULT WINAPI wide_birth(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	if (message == WM_NCCREATE || message == WM_CREATE) {
		const CREATESTRUCTA *const made = (const void *)lengthy;
		note(" wide %x", message);
		show_string(made->lpszName);
		show_string(made->lpszClass);
		note(" %x", (UINT)(ULONG_PTR)made->lpCreateParams);
	}
	return DefWindowProcW(window, message, wide, lengthy);
}

static void births(void)
{
	WNDCLASSA narrow = {0};
	WNDCLASSW wide = {0};
	narrow.lpfnWndProc = narrow_birth;
	narrow.lpszClassName = "RavenNarrowBirth";
	narrow.lpszMenuName = "Menu";
	narrow.hInstance = wide.hInstance = GetModuleHandleA(NULL);
	wide.lpfnWndProc = wide_birth;
	wide.lpszClassName = L"RavenWideBirth";
	wide.lpszMenuName = L"Menu";
	const ATOM one_atom = RegisterClassA(&narrow), other_atom = RegisterClassW(&wide);
	for (int way = 0; way < 12; ++way) {
		note("birth %d:", way);
		const void *const class_name = way & 4 ? way & 1 ? (const void *)(ULONG_PTR)one_atom : (const void *)(ULONG_PTR)other_atom :
			way & 1 ? way & 2 ? (const void *)"RavenNarrowBirth" : L"RavenNarrowBirth" : way & 2 ? (const void *)"RavenWideBirth" : L"RavenWideBirth";
		if (way & 4)
			note(" by number");
		HWND window;
		if (way & 2)
			window = CreateWindowExA(0, class_name, way & 8 ? NULL : narrow_text, WS_POPUP, 0, 0, 10, 10, NULL, NULL, narrow.hInstance, (void *)0x77);
		else
			window = CreateWindowExW(0, class_name, way & 8 ? NULL : wide_text, WS_POPUP, 0, 0, 10, 10, NULL, NULL, narrow.hInstance, (void *)0x77);
		WCHAR text[40] = {0};
		note(" text %d", GetWindowTextW(window, text, 40));
		show_string(text);
		note("\n");
		DestroyWindow(window);
	}
	WNDCLASSA described = {0};
	WNDCLASSW described_wide = {0};
	note("classes %d", GetClassInfoA(narrow.hInstance, "RavenNarrowBirth", &described) != 0);
	note(" %d", described.lpfnWndProc == narrow_birth);
	show_string(described.lpszMenuName);
	show_string(described.lpszClassName);
	note(" %d", GetClassInfoW(narrow.hInstance, L"RavenNarrowBirth", &described_wide) != 0);
	note(" %d", described_wide.lpfnWndProc == narrow_birth);
	show_string(described_wide.lpszMenuName);
	show_string(described_wide.lpszClassName);
	note(" %d", GetClassInfoA(narrow.hInstance, "RavenWideBirth", &described) != 0);
	note(" %d", described.lpfnWndProc == wide_birth);
	show_string(described.lpszMenuName);
	show_string(described.lpszClassName);
	note(" %d", GetClassInfoW(narrow.hInstance, L"RavenWideBirth", &described_wide) != 0);
	note(" %d", described_wide.lpfnWndProc == wide_birth);
	show_string(described_wide.lpszMenuName);
	note("\n");
}

static INT_PTR WINAPI narrow_dialog(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	BOOL done;
	seen("narrow", TRUE, message, wide, lengthy, &done);
	return done;
}

static INT_PTR WINAPI wide_dialog(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	BOOL done;
	seen("wide", FALSE, message, wide, lengthy, &done);
	return done;
}

static void dialogs(HWND narrow, HWND wide)
{
	static const struct { DLGTEMPLATE shape; WORD rest[6]; } shape = {{WS_POPUP, 0, 0, 0, 0, 50, 50}, {0, 0, 'd', 0, 0, 0}};
	for (int way = 0; way < 2; ++way) {
		const HWND dialog = way ? CreateDialogIndirectParamA(GetModuleHandleA(NULL), &shape.shape, NULL, narrow_dialog, 0) :
			CreateDialogIndirectParamW(GetModuleHandleA(NULL), &shape.shape, NULL, wide_dialog, 0);
		note("dialog %d: unicode", way);
		note(" %d", IsWindowUnicode(dialog));
		note(" %d", GetWindowLongPtrA(dialog, DWLP_DLGPROC) == (LONG_PTR)(way ? narrow_dialog : wide_dialog));
		note(" %d", GetWindowLongPtrW(dialog, DWLP_DLGPROC) == (LONG_PTR)(way ? narrow_dialog : wide_dialog));
		one(dialog, WM_SETTEXT, 0, 1);
		one(dialog, WM_CHAR, 0x20ac, 0);
		one(dialog, WM_SETTINGCHANGE, 0, 1);
		one(dialog, WM_GETTEXT, 20, 2);
		one(dialog, WM_NOTIFYFORMAT, 5, 0);
		note(" format %d", (int)SendMessageW(dialog, WM_NOTIFYFORMAT, (WPARAM)dialog, NF_QUERY));
		SetWindowLongPtrA(dialog, DWLP_DLGPROC, (LONG_PTR)narrow_dialog);
		one(dialog, WM_SETTEXT, 0, 1);
		SetWindowLongPtrW(dialog, DWLP_DLGPROC, (LONG_PTR)wide_dialog);
		one(dialog, WM_SETTEXT, 0, 1);
		note("\n");
		DestroyWindow(dialog);
	}
	for (int which_window = 0; which_window < 2; ++which_window) {
		const HWND window = which_window ? wide : narrow;
		note("format %d", (int)SendMessageW(window, WM_NOTIFYFORMAT, (WPARAM)window, NF_QUERY));
		note(" %d", (int)SendMessageA(window, WM_NOTIFYFORMAT, (WPARAM)window, NF_QUERY));
		note(" %d", (int)DefWindowProcA(window, WM_NOTIFYFORMAT, (WPARAM)window, NF_QUERY));
		note(" %d", (int)DefWindowProcW(window, WM_NOTIFYFORMAT, (WPARAM)window, NF_QUERY));
		/* The default procedures take text of their own kind whatever the window's is. */
		WCHAR text[40] = {0};
		char small[40] = {0};
		note(" default %d", (int)DefWindowProcA(window, WM_SETTEXT, 0, (LPARAM)narrow_text));
		note(" %d", GetWindowTextW(window, text, 40));
		show_string(text);
		note(" %d", (int)DefWindowProcW(window, WM_SETTEXT, 0, (LPARAM)L"\x3b1z"));
		note(" %d", GetWindowTextA(window, small, 40));
		show_string(small);
		note(" %d", (int)DefWindowProcA(window, WM_GETTEXT, 40, (LPARAM)small));
		show_string(small);
		note(" %d", (int)DefWindowProcW(window, WM_GETTEXT, 40, (LPARAM)text));
		show_string(text);
		note(" %d", (int)DefWindowProcA(window, WM_GETTEXTLENGTH, 0, 0));
		note(" %d", (int)DefWindowProcW(window, WM_GETTEXTLENGTH, 0, 0));
		note(" %d", InternalGetWindowText(window, text, 40));
		show_string(text);
		note("\n");
	}
}

/* The other ways to send. */
static void other_ways(HWND narrow, HWND wide)
{
	for (int which_window = 0; which_window < 2; ++which_window) {
		const HWND window = which_window ? wide : narrow;
		DWORD_PTR answer = 0;
		note("ways %d:", which_window);
		watching = TRUE;
		given = (LPARAM)narrow_text;
		note(" timeout");
		SendMessageTimeoutA(window, WM_SETTEXT, 0, given, 0, 1000, &answer);
		note(" = %d notify", (int)answer);
		SendNotifyMessageA(window, WM_SETTEXT, 0, given);
		note(" text");
		SetWindowTextA(window, narrow_text);
		given = (LPARAM)wide_text;
		note("; timeout");
		SendMessageTimeoutW(window, WM_SETTEXT, 0, given, 0, 1000, &answer);
		note(" = %d notify", (int)answer);
		SendNotifyMessageW(window, WM_SETTEXT, 0, given);
		note(" text");
		SetWindowTextW(window, wide_text);
		given = 0;
		char small[40] = {0};
		WCHAR text[40] = {0};
		note("; get %d", GetWindowTextA(window, small, 40));
		show_string(small);
		note(" %d", GetWindowTextW(window, text, 40));
		show_string(text);
		note(" length %d", GetWindowTextLengthA(window));
		note(" %d", GetWindowTextLengthW(window));
		watching = FALSE;
		note("\n");
	}
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	WNDCLASSA narrow = {0};
	WNDCLASSW wide = {0};
	narrow.lpfnWndProc = narrow_procedure;
	narrow.lpszClassName = "RavenNarrow";
	narrow.hInstance = wide.hInstance = GetModuleHandleA(NULL);
	wide.lpfnWndProc = wide_procedure;
	wide.lpszClassName = L"RavenWide";
	RegisterClassA(&narrow);
	RegisterClassW(&wide);
	const HWND narrow_window = make("RavenNarrow", TRUE), wide_window = make("RavenWide", FALSE);
	messages(narrow_window, wide_window);
	posts(narrow_window, wide_window);
	procedures();
	controls();
	births();
	dialogs(narrow_window, wide_window);
	other_ways(narrow_window, wide_window);
	measured_end();
	return 0;
}
