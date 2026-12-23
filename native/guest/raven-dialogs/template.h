/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Descriptions of dialogs put together in memory, for the libraries that ask the user something and carry no resources. */
#ifndef RAVEN_DIALOG_TEMPLATE_H
#define RAVEN_DIALOG_TEMPLATE_H

#include <windows.h>

/* The numbers of the system's window classes. */
#define DIALOG_BUTTON 0x80
#define DIALOG_EDIT 0x81
#define DIALOG_STATIC 0x82

/* A dialog's description has to start at a multiple of four. */
struct dialog_template {
	WORD words[512];
	DWORD count;
} __attribute__((aligned(4)));

static inline void put_word(struct dialog_template *to, WORD value)
{
	if (to->count < ARRAYSIZE(to->words))
		to->words[to->count++] = value;
}

static inline void put_string(struct dialog_template *to, const WCHAR *text)
{
	do
		put_word(to, *text);
	while (*text++);
}

/* The dialog itself, in the middle of its owner, with the number of controls that follow. */
static inline void begin_dialog(struct dialog_template *to, WORD controls, short width, short height, const WCHAR *title)
{
	const DWORD style = DS_MODALFRAME | DS_CENTER | DS_SETFONT | WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;

	to->count = 0;
	put_word(to, LOWORD(style));
	put_word(to, HIWORD(style));
	put_word(to, 0);
	put_word(to, 0);
	put_word(to, controls);
	put_word(to, 0);
	put_word(to, 0);
	put_word(to, width);
	put_word(to, height);
	put_word(to, 0);
	put_word(to, 0);
	put_string(to, title);
	put_word(to, 8);
	put_string(to, L"MS Shell Dlg");
}

static inline void put_control(struct dialog_template *to, DWORD style, short x, short y, short width, short height, WORD id, WORD kind, const WCHAR *text)
{
	to->count += to->count & 1;
	style |= WS_CHILD | WS_VISIBLE;
	put_word(to, LOWORD(style));
	put_word(to, HIWORD(style));
	put_word(to, 0);
	put_word(to, 0);
	put_word(to, x);
	put_word(to, y);
	put_word(to, width);
	put_word(to, height);
	put_word(to, id);
	put_word(to, 0xffff);
	put_word(to, kind);
	put_string(to, text);
	put_word(to, 0);
}

#endif
