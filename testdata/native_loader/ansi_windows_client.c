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
