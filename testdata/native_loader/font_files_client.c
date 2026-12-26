/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The file behind the font a device context draws with: the numbers of the font, its path, its size and its bytes. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "font_files_answers.inc"
#endif

typedef struct realization {
	DWORD size, flags, cache, instance;
	DWORD files;
	WORD face, simulations;
} realization;

typedef struct file_info {
	FILETIME time;
	LARGE_INTEGER size;
	WCHAR path[MAX_PATH];
} file_info;

static BOOL(WINAPI *short_info)(HDC, DWORD *);
static BOOL(WINAPI *long_info)(HDC, realization *);
static BOOL(WINAPI *about_file)(DWORD, DWORD, file_info *, SIZE_T, SIZE_T *);
static BOOL(WINAPI *file_data)(DWORD, DWORD, UINT64, void *, SIZE_T);

static BYTE from_context[64], from_font[64], from_disk[64];

static void show_numbers(HDC canvas)
{
	static const DWORD sizes[] = {0, 12, 16, 20, 24, 28};
	DWORD three[4] = {7, 7, 7, 7};
	for (int at = 0; at < ARRAYSIZE(sizes); ++at) {
		realization about;
		memset(&about, 0xcc, sizeof about);
		about.size = sizes[at];
		SetLastError(0xbeef);
		const BOOL done = long_info(canvas, &about);
		note("size %lu: %d", sizes[at], done);
		note(" %lu", about.size);
		if (done) {
			note(" %lx", about.flags & 15);
			note(" %d %d", about.cache != 0, about.instance != 0);
			if (sizes[at] == 24) {
				note(" %lu %d", about.files, about.face);
				note(" %d", about.simulations);
			}
		}
		note("\n");
	}
	const BOOL done = short_info(canvas, three);
	note("three %d %lx", done, three[0] & 15);
	note(" %d %d", three[1] != 0, three[2] != 0);
	note(" %lu\n", three[3]);
	note("no context %d", short_info(NULL, three));
	realization about = {sizeof about};
	note(" %d\n", long_info(NULL, &about));
}
