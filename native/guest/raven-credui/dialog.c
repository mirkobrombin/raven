/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The window that asks for a user name and a password, and the memory and text helpers of credui.dll. */
#include "credui.h"
#include "../raven-dialogs/template.h"

#define NAME_FIELD 101
#define PASSWORD_FIELD 102
#define SAVE_BOX 103
#define MESSAGE_TEXT 104
#define BANNER 105

HINSTANCE this_module;

BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

void *allocate(SIZE_T size)
{
	void *const memory = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);

	if (!memory)
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	return memory;
}

void release(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

WCHAR *widen(const char *text)
{
	const int size = text ? MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0) : 0;
	WCHAR *const wide = size ? allocate(size * sizeof *wide) : NULL;

	if (wide)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, size);
	return wide;
}

DWORD narrow(const WCHAR *text, char *out, DWORD room)
{
	const DWORD size = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);

	if (out && size <= room)
		WideCharToMultiByte(CP_ACP, 0, text, -1, out, size, NULL, NULL);
	return size;
}

void wipe_text(WCHAR *text)
{
	if (text)
		SecureZeroMemory(text, lstrlenW(text) * sizeof *text);
	release(text);
}

static void begin(HWND window, const struct question *question)
{
	const HWND name = GetDlgItem(window, NAME_FIELD);

	SetWindowTextW(window, question->title);
	SetDlgItemTextW(window, MESSAGE_TEXT, question->message);
	SetWindowTextW(name, question->user);
	SendMessageW(name, EM_LIMITTEXT, CREDUI_MAX_USERNAME_LENGTH, 0);
	SendDlgItemMessageW(window, PASSWORD_FIELD, EM_LIMITTEXT, CREDUI_MAX_PASSWORD_LENGTH, 0);
	SendMessageW(name, EM_SETREADONLY, question->keep_user, 0);
	if (question->show_save)
		CheckDlgButton(window, SAVE_BOX, question->save ? BST_CHECKED : BST_UNCHECKED);
	if (question->banner)
		SendDlgItemMessageW(window, BANNER, STM_SETIMAGE, IMAGE_BITMAP, (LPARAM)question->banner);
	/* With the name known, the password is what is left to type. */
	SetFocus(question->user[0] ? GetDlgItem(window, PASSWORD_FIELD) : name);
}
