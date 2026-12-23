/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of credui.dll share. */
#ifndef RAVEN_CREDUI_H
#define RAVEN_CREDUI_H

#define _CREDUI_
#include <windows.h>
#include <wincred.h>

#define EXPORT __declspec(dllexport)

/* What the user is asked and what comes of it. */
struct question {
	const WCHAR *title, *message;
	HBITMAP banner;
	HWND owner;
	WCHAR user[CREDUI_MAX_USERNAME_LENGTH + 1], password[CREDUI_MAX_PASSWORD_LENGTH + 1];
	BOOL show_save, save, keep_user;
};

extern HINSTANCE this_module;

BOOL fail(DWORD error);
void *allocate(SIZE_T size);
void release(void *memory);
/* Texts in the other encoding, in memory of their own; NULL for NULL. */
WCHAR *widen(const char *text);
/* The size a text needs in the program's code page, and the text itself when the room is enough. */
DWORD narrow(const WCHAR *text, char *out, DWORD room);
void wipe_text(WCHAR *text);

/* Shows the question; ERROR_SUCCESS or ERROR_CANCELLED. */
DWORD ask(struct question *question);

#endif
