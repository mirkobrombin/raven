/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The functions of windows and messages that take narrow characters. */
#include "ansi_faces.h"
#include "ansi_messages.h"

#undef GetWindowLongPtrA
#undef SetWindowLongPtrA
#undef GetClassLongPtrA
#undef SetClassLongPtrA

/* ---- between a procedure and its messages ---- */

static LRESULT pass_to_procedure(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return call_window_procedure((WNDPROC)way->procedure, window, message, wide, lengthy);
}

static LRESULT pass_to_dialog(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return (INT_PTR)call_window_procedure((WNDPROC)way->procedure, window, message, wide, lengthy);
}

LRESULT face_convert(BOOL to_narrow, WNDPROC procedure, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	const struct ansi_way way = {pass_to_procedure, (void *)procedure};
	return to_narrow ? ansi_to_narrow(&way, window, message, wide, lengthy) : ansi_to_wide(&way, window, message, wide, lengthy);
}

INT_PTR ansi_call_dialog(HWND dialog, DLGPROC procedure, UINT message, WPARAM wide, LPARAM lengthy)
{
	const struct ansi_way way = {pass_to_dialog, (void *)face_behind((WNDPROC)procedure, TRUE), TRUE};
	return ansi_to_narrow(&way, dialog, message, wide, lengthy);
}

LRESULT WINAPI CallWindowProcA(WNDPROC procedure, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	if (!procedure) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	return call_window_procedure(face_behind(procedure, TRUE), window, message, wide, lengthy);
}

LRESULT WINAPI CallWindowProcW(WNDPROC procedure, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	if (!procedure) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	return call_window_procedure(face_behind(procedure, FALSE), window, message, wide, lengthy);
}

static LRESULT pass_to_default(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return DefWindowProcW(window, message, wide, lengthy);
}

LRESULT WINAPI DefWindowProcA(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	static const struct ansi_way way = {pass_to_default};
	return ansi_to_wide(&way, window, message, wide, lengthy);
}

static LRESULT pass_to_document(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return DefMDIChildProcW(window, message, wide, lengthy);
}

LRESULT WINAPI DefMDIChildProcA(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	static const struct ansi_way way = {pass_to_document};
	return ansi_to_wide(&way, window, message, wide, lengthy);
}

static LRESULT pass_to_frame(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return DefFrameProcW(window, (HWND)way->options, message, wide, lengthy);
}

LRESULT WINAPI DefFrameProcA(HWND frame, HWND client, UINT message, WPARAM wide, LPARAM lengthy)
{
	const struct ansi_way way = {pass_to_frame, NULL, FALSE, FALSE, client};
	return ansi_to_wide(&way, frame, message, wide, lengthy);
}

/* ---- sending ---- */

/* A window whose own procedure is a narrow one of the program's. */
static BOOL narrow_window(HWND window)
{
	BOOL system;
	return face_hides_narrow((WNDPROC)GetWindowLongPtrW(window, GWLP_WNDPROC), &system) && !system;
}

static LRESULT send_narrow(LRESULT (*pass)(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy), const void *options,
	HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	const struct ansi_way way = {pass, NULL, FALSE, TRUE, options};
	if (!ansi_carries_text(message))
		return pass(&way, window, message, wide, lengthy);
	if (!narrow_window(window))
		return ansi_to_wide(&way, window, message, wide, lengthy);
	struct ansi_passage passage = {NULL, window, message, wide, lengthy, wide, lengthy};
	ansi_passage_begin(&passage);
	const LRESULT answer = pass(&way, window, message, wide, lengthy);
	ansi_passage_end(&passage);
	return answer;
}

static LRESULT pass_sent(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return SendMessageW(window, message, wide, lengthy);
}

LRESULT WINAPI SendMessageA(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return ansi_carries_text(message) ? send_narrow(pass_sent, NULL, window, message, wide, lengthy) : SendMessageW(window, message, wide, lengthy);
}

struct waiting {
	UINT flags, time;
	BOOL answered;
};

static LRESULT pass_waiting(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	struct waiting *const waiting = (struct waiting *)way->options;
	DWORD_PTR answer = 0;
	waiting->answered = SendMessageTimeoutW(window, message, wide, lengthy, waiting->flags, waiting->time, &answer) != 0;
	return answer;
}

LRESULT WINAPI SendMessageTimeoutA(HWND window, UINT message, WPARAM wide, LPARAM lengthy, UINT flags, UINT time, PDWORD_PTR answer)
{
	struct waiting waiting = {flags, time};
	const LRESULT given = send_narrow(pass_waiting, &waiting, window, message, wide, lengthy);
	if (!waiting.answered)
		return 0;
	if (answer)
		*answer = given;
	return TRUE;
}

/* A text a program sends on to every window without waiting has to outlast the call. */
static const WCHAR *kept_text(const char *text)
{
	static struct kept { struct kept *next; WCHAR text[1]; } *all;
	static SRWLOCK lock = SRWLOCK_INIT;
	const int count = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
	struct kept *made = HeapAlloc(GetProcessHeap(), 0, sizeof *made + count * sizeof(WCHAR)), *at;
	if (!made)
		return NULL;
	MultiByteToWideChar(CP_ACP, 0, text, -1, made->text, count);
	AcquireSRWLockExclusive(&lock);
	for (at = all; at && lstrcmpW(at->text, made->text); at = at->next)
		;
	if (at)
		HeapFree(GetProcessHeap(), 0, made);
	else {
		made->next = all;
		at = all = made;
	}
	ReleaseSRWLockExclusive(&lock);
	return at->text;
}

BOOL WINAPI SendNotifyMessageA(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	if (window == HWND_BROADCAST && (message == WM_SETTINGCHANGE || message == WM_DEVMODECHANGE) && (ULONG_PTR)lengthy > 0xffff)
		lengthy = (LPARAM)kept_text((const char *)lengthy);
	else if (ansi_carries_pointer(message) && lengthy) {
		SetLastError(ERROR_MESSAGE_SYNC_ONLY);
		return FALSE;
	}
	return SendNotifyMessageW(window, message, ansi_wide_word(message, wide), lengthy);
}

BOOL WINAPI PostMessageA(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return PostMessageW(window, message, ansi_posted_word(message, wide), lengthy);
}

BOOL WINAPI PostThreadMessageA(DWORD thread, UINT message, WPARAM wide, LPARAM lengthy)
{
	return PostThreadMessageW(thread, message, ansi_posted_word(message, wide), lengthy);
}

/* ---- the queue ---- */

BOOL WINAPI PeekMessageA(LPMSG message, HWND window, UINT first, UINT last, UINT flags)
{
	const BOOL found = PeekMessageW(message, window, first, last, flags);
	if (found)
		message->wParam = ansi_narrow_word(message->message, message->wParam);
	return found;
}

BOOL WINAPI GetMessageA(LPMSG message, HWND window, UINT first, UINT last)
{
	const BOOL found = GetMessageW(message, window, first, last);
	if (found > 0)
		message->wParam = ansi_narrow_word(message->message, message->wParam);
	return found;
}

LRESULT WINAPI DispatchMessageA(const MSG *message)
{
	MSG passed = *message;
	passed.wParam = ansi_wide_word(message->message, message->wParam);
	if (passed.wParam == message->wParam)
		return DispatchMessageW(message);
	struct ansi_passage passage = {NULL, message->hwnd, message->message, message->wParam, message->lParam, passed.wParam, passed.lParam};
	ansi_passage_begin(&passage);
	const LRESULT answer = DispatchMessageW(&passed);
	ansi_passage_end(&passage);
	return answer;
}

BOOL WINAPI IsDialogMessageA(HWND dialog, LPMSG message)
{
	MSG passed = *message;
	passed.wParam = ansi_wide_word(message->message, message->wParam);
	return IsDialogMessageW(dialog, &passed);
}

int WINAPI TranslateAcceleratorA(HWND window, HACCEL table, LPMSG message)
{
	MSG passed = *message;
	passed.wParam = ansi_wide_word(message->message, message->wParam);
	return TranslateAcceleratorW(window, table, &passed);
}

/* ---- titles ---- */

BOOL WINAPI SetWindowTextA(HWND window, LPCSTR text)
{
	DWORD process = 0;
	if (!GetWindowThreadProcessId(window, &process)) {
		SetLastError(ERROR_INVALID_WINDOW_HANDLE);
		return FALSE;
	}
	if (process == GetCurrentProcessId())
		return SendMessageA(window, WM_SETTEXT, 0, (LPARAM)text) >= 0;
	WCHAR *const wide = text ? (WCHAR *)kept_text(text) : NULL;
	return SetWindowTextW(window, wide);
}

int WINAPI GetWindowTextA(HWND window, LPSTR text, int room)
{
	DWORD process = 0;
	if (!text || room <= 0)
		return 0;
	text[0] = 0;
	if (!GetWindowThreadProcessId(window, &process)) {
		SetLastError(ERROR_INVALID_WINDOW_HANDLE);
		return 0;
	}
	if (process == GetCurrentProcessId()) {
		const int length = (int)SendMessageA(window, WM_GETTEXT, room, (LPARAM)text);
		if (length < room)
			return length;
		text[room - 1] = 0;
		return room - 1;
	}
	WCHAR wide[1024];
	char made[4096];
	const int size = WideCharToMultiByte(CP_ACP, 0, wide, GetWindowTextW(window, wide, ARRAYSIZE(wide)), made, sizeof made, NULL, NULL);
	const int given = min(size, room - 1);
	CopyMemory(text, made, given);
	text[given] = 0;
	return given;
}

int WINAPI GetWindowTextLengthA(HWND window)
{
	DWORD process = 0;
	if (GetWindowThreadProcessId(window, &process) && process == GetCurrentProcessId())
		return (int)SendMessageA(window, WM_GETTEXTLENGTH, 0, 0);
	return GetWindowTextLengthW(window);
}

/* ---- the procedures as narrow functions tell and take them ---- */

BOOL WINAPI IsWindowUnicode(HWND window)
{
	const WNDPROC procedure = (WNDPROC)GetWindowLongPtrW(window, GWLP_WNDPROC);
	return procedure ? !face_hides_narrow(procedure, NULL) : IsWindow(window);
}

LONG_PTR WINAPI GetWindowLongPtrA(HWND window, int index)
{
	const LONG_PTR value = GetWindowLongPtrW(window, index);
	BOOL narrow;
	if (index == GWLP_WNDPROC || index == DWLP_DLGPROC && value && dialog_kind(window, &narrow))
		return (LONG_PTR)face_taking_narrow((WNDPROC)value);
	return value;
}

LONG_PTR WINAPI SetWindowLongPtrA(HWND window, int index, LONG_PTR value)
{
	BOOL narrow;
	if (index == GWLP_WNDPROC)
		return (LONG_PTR)face_taking_narrow((WNDPROC)SetWindowLongPtrW(window, index, (LONG_PTR)face_taking_wide((WNDPROC)value)));
	/* A dialog's procedure takes the characters the dialog was made with, through whichever function it is given. */
	if (index == DWLP_DLGPROC && value && dialog_kind(window, &narrow))
		return (LONG_PTR)face_taking_narrow((WNDPROC)SetWindowLongPtrW(window, index, (LONG_PTR)(narrow ? face_taking_wide((WNDPROC)value) : face_behind((WNDPROC)value, FALSE))));
	return SetWindowLongPtrW(window, index, value);
}

ULONG_PTR WINAPI GetClassLongPtrA(HWND window, int index)
{
	const LONG_PTR value = GetClassLongPtrW(window, index);
	return index == GCLP_WNDPROC ? (LONG_PTR)face_taking_narrow((WNDPROC)value) : value;
}

ULONG_PTR WINAPI SetClassLongPtrA(HWND window, int index, LONG_PTR value)
{
	if (index == GCLP_WNDPROC)
		return (LONG_PTR)face_taking_narrow((WNDPROC)SetClassLongPtrW(window, index, (LONG_PTR)face_taking_wide((WNDPROC)value)));
	return SetClassLongPtrW(window, index, value);
}

#ifdef _WIN64
LONG WINAPI GetWindowLongA(HWND window, int index) { return GetWindowLongW(window, index); }
LONG WINAPI SetWindowLongA(HWND window, int index, LONG value) { return SetWindowLongW(window, index, value); }
DWORD WINAPI GetClassLongA(HWND window, int index) { return GetClassLongW(window, index); }
DWORD WINAPI SetClassLongA(HWND window, int index, LONG value) { return SetClassLongW(window, index, value); }
#else
LONG WINAPI GetWindowLongA(HWND window, int index) { return GetWindowLongPtrA(window, index); }
LONG WINAPI SetWindowLongA(HWND window, int index, LONG value) { return SetWindowLongPtrA(window, index, value); }
DWORD WINAPI GetClassLongA(HWND window, int index) { return GetClassLongPtrA(window, index); }
DWORD WINAPI SetClassLongA(HWND window, int index, LONG value) { return SetClassLongPtrA(window, index, value); }
#endif

/* ---- classes and windows ---- */

/* A name for a call: numbers go on as they are. */
struct name {
	WCHAR *heap;
	WCHAR room[128];
};

static const WCHAR *wide_name(struct name *name, const char *text)
{
	name->heap = NULL;
	if ((ULONG_PTR)text < 0x10000)
		return (const WCHAR *)text;
	const int count = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
	WCHAR *to = name->room;
	if (count > ARRAYSIZE(name->room) && !(to = name->heap = HeapAlloc(GetProcessHeap(), 0, count * sizeof *to)))
		return NULL;
	MultiByteToWideChar(CP_ACP, 0, text, -1, to, count);
	return to;
}

static void name_done(struct name *name)
{
	if (name->heap) {
		const DWORD error = GetLastError();
		HeapFree(GetProcessHeap(), 0, name->heap);
		SetLastError(error);
	}
}

/* A class tells its menu's name for as long as the program runs. */
static const char *kept_name(const WCHAR *text)
{
	static struct kept { struct kept *next; char text[1]; } *all;
	static SRWLOCK lock = SRWLOCK_INIT;
	if ((ULONG_PTR)text < 0x10000)
		return (const char *)text;
	const int size = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
	struct kept *made = HeapAlloc(GetProcessHeap(), 0, sizeof *made + size), *at;
	if (!made)
		return NULL;
	WideCharToMultiByte(CP_ACP, 0, text, -1, made->text, size, NULL, NULL);
	AcquireSRWLockExclusive(&lock);
	for (at = all; at && lstrcmpA(at->text, made->text); at = at->next)
		;
	if (at)
		HeapFree(GetProcessHeap(), 0, made);
	else {
		made->next = all;
		at = all = made;
	}
	ReleaseSRWLockExclusive(&lock);
	return at->text;
}

ATOM WINAPI RegisterClassExA(const WNDCLASSEXA *definition)
{
	struct name name, menu;
	WNDCLASSEXW made = *(const WNDCLASSEXW *)definition;
	made.lpszClassName = wide_name(&name, definition->lpszClassName);
	made.lpszMenuName = wide_name(&menu, definition->lpszMenuName);
	made.lpfnWndProc = face_taking_wide(definition->lpfnWndProc);
	const ATOM atom = RegisterClassExW(&made);
	name_done(&name);
	name_done(&menu);
	return atom;
}

ATOM WINAPI RegisterClassA(const WNDCLASSA *definition)
{
	struct name name, menu;
	WNDCLASSW made = *(const WNDCLASSW *)definition;
	made.lpszClassName = wide_name(&name, definition->lpszClassName);
	made.lpszMenuName = wide_name(&menu, definition->lpszMenuName);
	made.lpfnWndProc = face_taking_wide(definition->lpfnWndProc);
	const ATOM atom = RegisterClassW(&made);
	name_done(&name);
	name_done(&menu);
	return atom;
}

BOOL WINAPI GetClassInfoExA(HINSTANCE instance, LPCSTR class_name, LPWNDCLASSEXA definition)
{
	struct name name;
	const BOOL found = GetClassInfoExW(instance, wide_name(&name, class_name), (WNDCLASSEXW *)definition);
	name_done(&name);
	if (found) {
		definition->lpfnWndProc = face_taking_narrow(definition->lpfnWndProc);
		definition->lpszMenuName = kept_name((const WCHAR *)definition->lpszMenuName);
		definition->lpszClassName = class_name;
	}
	return found;
}

BOOL WINAPI GetClassInfoA(HINSTANCE instance, LPCSTR class_name, LPWNDCLASSA definition)
{
	struct name name;
	const BOOL found = GetClassInfoW(instance, wide_name(&name, class_name), (WNDCLASSW *)definition);
	name_done(&name);
	if (found) {
		definition->lpfnWndProc = face_taking_narrow(definition->lpfnWndProc);
		definition->lpszMenuName = kept_name((const WCHAR *)definition->lpszMenuName);
		definition->lpszClassName = class_name;
	}
	return found;
}

void ansi_mark(HWND window)
{
	const WNDPROC marked = face_marked((WNDPROC)GetWindowLongPtrW(window, GWLP_WNDPROC));
	if (marked)
		SetWindowLongPtrW(window, GWLP_WNDPROC, (LONG_PTR)marked);
}

HWND WINAPI CreateWindowExA(DWORD extended, LPCSTR class_name, LPCSTR title, DWORD style, int left, int top, int width, int height, HWND parent, HMENU menu,
	HINSTANCE instance, LPVOID parameter)
{
	struct name name, text;
	const WCHAR *shown;
	if ((ULONG_PTR)title > 0xffff && (BYTE)title[0] == 0xff && title[1]) {
		/* A resource's number stands in the place of the text. */
		text.heap = NULL;
		text.room[0] = 0xffff;
		text.room[1] = MAKEWORD(title[1], title[2]);
		text.room[2] = 0;
		shown = text.room;
	} else
		shown = wide_name(&text, title);
	const HWND window = CreateWindowExW(extended, wide_name(&name, class_name), shown, style, left, top, width, height, parent, menu, instance, parameter);
	name_done(&name);
	name_done(&text);
	if (window) {
		const DWORD error = GetLastError();
		ansi_mark(window);
		SetLastError(error);
	}
	return window;
}
