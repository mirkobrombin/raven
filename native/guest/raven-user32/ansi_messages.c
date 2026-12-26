/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Messages that carry text, taken from one kind of characters to the other on their way between a sender and a window procedure. */
#include "ansi_messages.h"

/* A text made for a call, on the stack when it is short. */
struct text {
	void *heap;
	WCHAR room[128];
};

static void *text_room(struct text *text, SIZE_T bytes)
{
	text->heap = NULL;
	if (bytes <= sizeof text->room)
		return text->room;
	return text->heap = HeapAlloc(GetProcessHeap(), 0, bytes);
}

static void text_done(struct text *text)
{
	if (text->heap)
		HeapFree(GetProcessHeap(), 0, text->heap);
}

/* A title may be a resource's number after a mark, which is not text. */
static const WCHAR *widen(struct text *text, const char *from)
{
	text->heap = NULL;
	if ((ULONG_PTR)from < 0x10000)
		return (const WCHAR *)from;
	if ((BYTE)from[0] == 0xff && from[1]) {
		text->room[0] = 0xffff;
		text->room[1] = MAKEWORD(from[1], from[2]);
		text->room[2] = 0;
		return text->room;
	}
	const int count = MultiByteToWideChar(CP_ACP, 0, from, -1, NULL, 0);
	WCHAR *const to = text_room(text, count * sizeof *to);
	if (to)
		MultiByteToWideChar(CP_ACP, 0, from, -1, to, count);
	return to;
}

static const char *narrow(struct text *text, const WCHAR *from)
{
	text->heap = NULL;
	if ((ULONG_PTR)from < 0x10000)
		return (const char *)from;
	if (from[0] == 0xffff) {
		char *const mark = (char *)text->room;
		mark[0] = (char)0xff;
		mark[1] = LOBYTE(from[1]);
		mark[2] = HIBYTE(from[1]);
		mark[3] = 0;
		return mark;
	}
	const int count = WideCharToMultiByte(CP_ACP, 0, from, -1, NULL, 0, NULL, NULL);
	char *const to = text_room(text, count);
	if (to)
		WideCharToMultiByte(CP_ACP, 0, from, -1, to, count, NULL, NULL);
	return to;
}

/* ---- characters ---- */

static BOOL is_character(UINT message)
{
	switch (message) {
	case WM_CHAR:
	case WM_DEADCHAR:
	case WM_SYSCHAR:
	case WM_SYSDEADCHAR:
	case WM_IME_CHAR:
	case WM_MENUCHAR:
	case WM_CHARTOITEM:
	case EM_SETPASSWORDCHAR:
		return TRUE;
	}
	return FALSE;
}
