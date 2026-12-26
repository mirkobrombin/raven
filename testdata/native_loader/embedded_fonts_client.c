/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * t2embed: whether a font may be put into a document, putting it there, and using it from there. */
#include <windows.h>
#include "embedded_by_windows.h"
#include "made_font.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "embedded_fonts_answers.inc"
#endif

typedef ULONG(__cdecl *mover)(void *, void *, ULONG);
typedef struct {
	USHORT size, length;
	USHORT *text;
} root_name;

static LONG(WINAPI *embed)(HDC, ULONG, ULONG, ULONG *, ULONG *, mover, void *, USHORT *, USHORT, USHORT, root_name *);
static LONG(WINAPI *embed_file)(HDC, LPCSTR, USHORT, ULONG, ULONG, ULONG *, ULONG *, mover, void *, USHORT *, USHORT, USHORT, root_name *);
static LONG(WINAPI *load)(HANDLE *, ULONG, ULONG *, ULONG, ULONG *, mover, void *, LPWSTR, LPSTR, root_name *);
static LONG(WINAPI *about)(ULONG, ULONG *, ULONG, ULONG *, mover, void *, root_name *);
static LONG(WINAPI *unload)(HANDLE, ULONG, ULONG *);
static LONG(WINAPI *kind_of)(HDC, ULONG *);
static LONG(WINAPI *enabled)(HDC, BOOL *);
static LONG(WINAPI *enabled_by_name)(LPCSTR, BOOL *);
static LONG(WINAPI *enable)(LPCSTR, BOOL);
static LONG(WINAPI *characters)(HDC, UCHAR *, ULONG, USHORT *, ULONG, ULONG);
static LONG(WINAPI *new_name)(HANDLE *, LPWSTR, LONG, LPSTR, LONG);

static made_font font;
static HDC canvas;

typedef struct {
	BYTE bytes[8192];
	DWORD size, at, calls;
} document;

static document made;

static ULONG __cdecl put(void *context, void *data, ULONG size)
{
	document *const to = context;
	++to->calls;
	if (size > sizeof to->bytes - to->size)
		return 0;
	CopyMemory(to->bytes + to->size, data, size);
	to->size += size;
	return size;
}

static ULONG __cdecl get(void *context, void *data, ULONG size)
{
	document *const from = context;
	const ULONG given = min(size, from->size - from->at);
	++from->calls;
	CopyMemory(data, from->bytes + from->at, given);
	from->at += given;
	return given;
}

static void show_tables(const BYTE *bytes, DWORD size)
{
	const DWORD count = size > 12 ? bytes[4] << 8 | bytes[5] : 0;
	note(" tables %lu", count);
	for (DWORD at = 0; at < count && at < 32 && 28 + at * 16 <= size; ++at) {
		const BYTE *const entry = bytes + 12 + at * 16;
		note(" %c%c", entry[0], entry[1]);
		note("%c%c", entry[2], entry[3]);
		note(":%lu", font_read(entry + 12));
	}
}
