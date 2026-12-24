/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ODBC components: small dialogs that are written in memory. */
#ifndef RAVEN_ODBC32_DIALOG_H
#define RAVEN_ODBC32_DIALOG_H

#include <windows.h>

/* The parts of a dialog one behind the other, laid out as DLGTEMPLATE wants them. */
static inline WORD *put_words(WORD *at, const WCHAR *text)
{
	do
		*at++ = *text;
	while (*text++);
	return at;
}

static inline WORD *put_item(WORD *at, DWORD style, short x, short y, short width, short height, WORD id, WORD class, const WCHAR *text)
{
	DLGITEMTEMPLATE *item;
	at = (WORD *)(((ULONG_PTR)at + 3) & ~(ULONG_PTR)3);
	item = (DLGITEMTEMPLATE *)at;
	item->style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | style;
	item->dwExtendedStyle = 0;
	item->x = x, item->y = y, item->cx = width, item->cy = height;
	item->id = id;
	at = (WORD *)(item + 1);
	*at++ = 0xffff;
	*at++ = class;
	at = put_words(at, text);
	*at++ = 0;
	return at;
}

static inline WORD *begin_dialog(DLGTEMPLATE *dialog, const WCHAR *title, WORD items, short width, short height)
{
	WORD *at = (WORD *)(dialog + 1);
	dialog->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE | DS_MODALFRAME | DS_CENTER | DS_SETFONT;
	dialog->dwExtendedStyle = 0;
	dialog->cdit = items;
	dialog->x = dialog->y = 0;
	dialog->cx = width;
	dialog->cy = height;
	*at++ = 0;
	*at++ = 0;
	at = put_words(at, title);
	*at++ = 8;
	return put_words(at, L"MS Shell Dlg");
}

enum { DIALOG_BUTTON = 0x80, DIALOG_LIST = 0x83 };

#endif
