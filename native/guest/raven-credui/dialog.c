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

static INT_PTR CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	struct question *const question = (struct question *)GetWindowLongPtrW(window, DWLP_USER);

	if (message == WM_INITDIALOG) {
		SetWindowLongPtrW(window, DWLP_USER, lparam);
		begin(window, (const struct question *)lparam);
		return FALSE;
	}
	if (message != WM_COMMAND || (LOWORD(wparam) != IDOK && LOWORD(wparam) != IDCANCEL))
		return FALSE;
	if (LOWORD(wparam) == IDOK) {
		GetDlgItemTextW(window, NAME_FIELD, question->user, ARRAYSIZE(question->user));
		GetDlgItemTextW(window, PASSWORD_FIELD, question->password, ARRAYSIZE(question->password));
		if (question->show_save)
			question->save = IsDlgButtonChecked(window, SAVE_BOX) == BST_CHECKED;
	}
	EndDialog(window, LOWORD(wparam));
	return TRUE;
}

DWORD ask(struct question *question)
{
	/* A banner is 320 by 60 pixels. */
	const short top = question->banner ? 40 : 0;
	const short bottom = top + (question->show_save ? 88 : 74);
	struct dialog_template template;
	INT_PTR answer;

	begin_dialog(&template, 7 + (question->banner != NULL) + (question->show_save != FALSE), 220, bottom + 22, L"");
	if (question->banner)
		put_control(&template, SS_BITMAP, 0, 0, 220, 38, BANNER, DIALOG_STATIC, L"");
	put_control(&template, SS_LEFT | SS_NOPREFIX, 7, top + 7, 206, 26, MESSAGE_TEXT, DIALOG_STATIC, L"");
	put_control(&template, SS_LEFT, 7, top + 40, 60, 8, (WORD)-1, DIALOG_STATIC, L"&User name:");
	put_control(&template, WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 70, top + 38, 143, 12, NAME_FIELD, DIALOG_EDIT, L"");
	put_control(&template, SS_LEFT, 7, top + 58, 60, 8, (WORD)-1, DIALOG_STATIC, L"&Password:");
	put_control(&template, WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, 70, top + 56, 143, 12, PASSWORD_FIELD, DIALOG_EDIT, L"");
	if (question->show_save)
		put_control(&template, BS_AUTOCHECKBOX | WS_TABSTOP, 70, top + 73, 143, 10, SAVE_BOX, DIALOG_BUTTON, L"&Remember my password");
	put_control(&template, BS_DEFPUSHBUTTON | WS_TABSTOP, 108, bottom, 50, 14, IDOK, DIALOG_BUTTON, L"OK");
	put_control(&template, BS_PUSHBUTTON | WS_TABSTOP, 163, bottom, 50, 14, IDCANCEL, DIALOG_BUTTON, L"Cancel");
	answer = DialogBoxIndirectParamW(this_module, (const DLGTEMPLATE *)template.words, question->owner, procedure, (LPARAM)question);
	if (answer == -1)
		return GetLastError();
	return answer == IDOK ? ERROR_SUCCESS : ERROR_CANCELLED;
}

EXPORT BOOL WINAPI CredUIInitControls(void) { return TRUE; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		this_module = instance;
	return TRUE;
}
