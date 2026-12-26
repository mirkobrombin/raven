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

/* The low word is one character or two narrow ones; what a message keeps above it stays. */
static WPARAM wide_character(WPARAM given)
{
	const char bytes[2] = {LOBYTE(given), HIBYTE(given)};
	WCHAR characters[2] = {0, 0};
	if (!bytes[1]) {
		if (!bytes[0])
			return given;
		MultiByteToWideChar(CP_ACP, 0, bytes, 1, characters, 2);
		return (given & ~(WPARAM)0xffff) | characters[0];
	}
	if (IsDBCSLeadByte(bytes[0])) {
		MultiByteToWideChar(CP_ACP, 0, bytes, 2, characters, 2);
		return characters[0];
	}
	MultiByteToWideChar(CP_ACP, 0, bytes, 1, &characters[0], 1);
	MultiByteToWideChar(CP_ACP, 0, bytes + 1, 1, &characters[1], 1);
	return characters[0] | (WPARAM)characters[1] << 16;
}

static WPARAM narrow_character(WPARAM given)
{
	const WCHAR character = LOWORD(given);
	BYTE bytes[4] = {0};
	if (!character)
		return given;
	WideCharToMultiByte(CP_ACP, 0, &character, 1, (char *)bytes, sizeof bytes, NULL, NULL);
	return (given & ~(WPARAM)0xffff) | MAKEWORD(bytes[0], bytes[1]);
}

WPARAM ansi_wide_word(UINT message, WPARAM given) { return is_character(message) ? wide_character(given) : given; }
WPARAM ansi_narrow_word(UINT message, WPARAM given) { return is_character(message) ? narrow_character(given) : given; }

/* A posted character is a single one. */
WPARAM ansi_posted_word(UINT message, WPARAM given)
{
	return !is_character(message) ? given : message == WM_MENUCHAR || message == WM_CHARTOITEM ? wide_character(given) : wide_character(LOBYTE(given));
}

/* ---- which messages carry text ---- */

enum carried { NOTHING, CHARACTER, GIVEN_TEXT, CREATION, DOCUMENT, FETCHED_TEXT, FETCHED_NAME, FETCHED_LINE, TEXT_LENGTH, ITEM_TEXT, ITEM_FETCHED, ITEM_LENGTH };

static enum carried carried_by(UINT message)
{
	switch (message) {
	case WM_SETTEXT:
	case WM_SETTINGCHANGE:
	case WM_DEVMODECHANGE:
	case EM_REPLACESEL:
	case CB_DIR:
	case LB_DIR:
	case LB_ADDFILE:
		return GIVEN_TEXT;
	case WM_NCCREATE:
	case WM_CREATE:
		return CREATION;
	case WM_MDICREATE:
		return DOCUMENT;
	case WM_GETTEXT:
		return FETCHED_TEXT;
	case WM_ASKCBFORMATNAME:
		return FETCHED_NAME;
	case EM_GETLINE:
		return FETCHED_LINE;
	case WM_GETTEXTLENGTH:
		return TEXT_LENGTH;
	case CB_ADDSTRING:
	case CB_INSERTSTRING:
	case CB_FINDSTRING:
	case CB_FINDSTRINGEXACT:
	case CB_SELECTSTRING:
	case LB_ADDSTRING:
	case LB_INSERTSTRING:
	case LB_FINDSTRING:
	case LB_FINDSTRINGEXACT:
	case LB_SELECTSTRING:
		return ITEM_TEXT;
	case CB_GETLBTEXT:
	case LB_GETTEXT:
		return ITEM_FETCHED;
	case CB_GETLBTEXTLEN:
	case LB_GETTEXTLEN:
		return ITEM_LENGTH;
	}
	return is_character(message) ? CHARACTER : NOTHING;
}

/* A list whose owner draws it keeps numbers in place of texts unless it says otherwise. */
static BOOL holds_texts(HWND window, UINT message)
{
	const DWORD style = GetWindowLongW(window, GWL_STYLE);
	if (message >= LB_ADDSTRING)
		return !(style & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE)) || style & LBS_HASSTRINGS;
	return !(style & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) || style & CBS_HASSTRINGS;
}
