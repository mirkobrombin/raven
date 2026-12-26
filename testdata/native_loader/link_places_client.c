/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Where a shortcut's file was, as linkinfo.dll keeps it, and what ksuser.dll says of handles that are no filters. The label and the serial
 * number of the volume are the machine's own, so places after the label are told without its length. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "link_places_answers.inc"
#endif

static BOOL (WINAPI *create)(LPCWSTR, BYTE **), (WINAPI *valid)(const void *), (WINAPI *part)(const void *, DWORD, const void **);
static BOOL (WINAPI *resolve)(const void *, LPWSTR, DWORD, HWND, DWORD *, void **), (WINAPI *resolve_narrow)(const void *, LPSTR, DWORD, HWND, DWORD *, void **);
static BOOL (WINAPI *canonical)(LPCWSTR, LPWSTR, DWORD *, LPWSTR, LPWSTR *), (WINAPI *disconnect)(const void *);
static int (WINAPI *referents)(const void *, const void *), (WINAPI *volumes)(const void *, const void *);
static void (WINAPI *destroy)(void *);

static void note_path(const WCHAR *path)
{
	for (; *path; ++path)
		note(*path < 127 ? "%c" : "<%x>", *path);
}

static void note_place(const BYTE *made, int label, int place)
{
	const DWORD *const head = (const DWORD *)made;
	/* The label ends the volume's part, before the path. */
	const BOOL after = head[3] && place > (int)head[3] + 16;
	note(" %d", place - (after ? label : 0));
}

static void one_link(const WCHAR *path, BYTE **made)
{
	SetLastError(0);
	const BOOL done = create(path, made);
	const DWORD error = GetLastError();
	note("link ");
	note_path(path);
	/* What a success leaves behind in the last error says nothing. */
	note(": %d %u", done, done ? 0 : (UINT)error);
	if (!done) {
		*made = NULL;
		note("\n");
		return;
	}
	const DWORD *const head = (const DWORD *)*made;
	int label = 0;
	if (head[3])
		label = lstrlenA((const char *)*made + head[3] + ((const DWORD *)(*made + head[3]))[3]);
	note(" size");
	note_place(*made, label, (int)head[0]);
	note(" head %u kind %x at", (UINT)head[1], (UINT)head[2]);
	for (int at = 3; at < (int)head[1] / 4; ++at)
		note_place(*made, label, (int)head[at]);
	if (head[3]) {
		const DWORD *const volume = (const DWORD *)(*made + head[3]);
		note(" volume %u drive %u label at %u", (UINT)volume[0] - label, (UINT)volume[1], (UINT)volume[3]);
	}
	note(" valid %d\n", valid(*made));
	for (DWORD kind = 0; kind < 13; ++kind) {
		const void *there = NULL;
		const BOOL has = part(*made, kind, &there);
		note(" %u:%d", (UINT)kind, has);
		if (there)
			note_place(*made, label, (int)((const BYTE *)there - *made));
	}
	note("\n");
	for (DWORD flags = 0; flags < 5; ++flags) {
		WCHAR back[MAX_PATH] = L"-";
		DWORD out = 77;
		SetLastError(0);
		const BOOL found = resolve(*made, back, flags, NULL, &out, NULL);
		const DWORD why = GetLastError();
		note(" flags %x: %d %u out %x ", (UINT)flags, found, (UINT)why, (UINT)out);
		note_path(back);
		note("\n");
	}
	char narrow[MAX_PATH] = "-";
	DWORD out = 77;
	const BOOL found = resolve_narrow(*made, narrow, 0, NULL, &out, NULL);
	note(" narrow %d %s\n", found, narrow);
}
