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

static void show_file(HDC canvas)
{
	realization about = {sizeof about}, again = {sizeof again};
	file_info info;
	SIZE_T needed = 0;
	DWORD error;
	BOOL done;
	long_info(canvas, &about);
	long_info(canvas, &again);
	note("the same %d\n", about.instance == again.instance);
	memset(&info, 0, sizeof info);
	done = about_file(about.instance, 0, &info, sizeof info, &needed);
	const HANDLE file = CreateFileW(info.path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	LARGE_INTEGER size = {{0}};
	FILETIME written = {0};
	DWORD got = 0;
	GetFileSizeEx(file, &size);
	GetFileTime(file, NULL, NULL, &written);
	ReadFile(file, from_disk, sizeof from_disk, &got, NULL);
	CloseHandle(file);
	note("file %d", done);
	note(" opens %d", file != INVALID_HANDLE_VALUE);
	note(" size %d", size.QuadPart == info.size.QuadPart);
	note(" time %d", !CompareFileTime(&written, &info.time));
	note(" needed %d", (int)(needed - lstrlenW(info.path) * sizeof(WCHAR)));
	note("\n");
	const DWORD whole = GetFontData(canvas, 0, 0, NULL, 0);
	GetFontData(canvas, 0, 0, from_context, sizeof from_context);
	done = file_data(about.instance, 0, 0, from_font, sizeof from_font);
	note("data %d", done);
	note(" %d", whole == info.size.LowPart);
	note(" %d", !memcmp(from_font, from_context, sizeof from_font));
	note(" %d", !memcmp(from_font, from_disk, sizeof from_font));
	note("\n");

	const SIZE_T full = needed;
	const SIZE_T rooms[] = {0, 8, 16, 18, full - 1, full};
	for (int at = 0; at < ARRAYSIZE(rooms); ++at) {
		needed = 7;
		SetLastError(0xbeef);
		done = about_file(about.instance, 0, &info, rooms[at], &needed);
		error = GetLastError();
		note("room %d: %d %lu", at, done, done ? 0 : error);
		note(" %d\n", needed == full);
	}
	SetLastError(0xbeef);
	needed = 7;
	done = about_file(about.instance, 0, NULL, 0, &needed);
	error = GetLastError();
	note("nowhere %d %lu", done, error);
	note(" %d\n", needed == full);
	SetLastError(0xbeef);
	done = about_file(0xdeadbeef, 0, &info, sizeof info, &needed);
	error = GetLastError();
	note("nobody %d %lu\n", done, error);
	SetLastError(0xbeef);
	done = about_file(about.instance, 5, &info, sizeof info, &needed);
	error = GetLastError();
	note("fifth %d %lu\n", done, error);

	SetLastError(0xbeef);
	done = file_data(about.instance, 0, 0, NULL, 0);
	error = GetLastError();
	note("nothing %d %lu\n", done, error);
	SetLastError(0xbeef);
	done = file_data(about.instance, 0, 0, NULL, 4);
	error = GetLastError();
	note("no buffer %d %lu\n", done, error);
	const struct {
		DWORD font, file;
		UINT64 offset;
		SIZE_T size;
	} asked[] = {{about.instance, 0, 0, 0}, {about.instance, 0, 4, 4}, {about.instance, 0, whole - 4, 4}, {about.instance, 0, whole - 4, 5}, {about.instance, 0, whole, 1},
		{about.instance, 0, whole, 0}, {about.instance, 0, ~(UINT64)0, 1}, {about.instance, 5, 0, 4}, {0xdeadbeef, 0, 0, 4}, {0xdeadbeef, 0, 0, 0}};
	for (int at = 0; at < ARRAYSIZE(asked); ++at) {
		memset(from_font, 0xcc, sizeof from_font);
		SetLastError(0xbeef);
		done = file_data(asked[at].font, asked[at].file, asked[at].offset, from_font, asked[at].size);
		error = GetLastError();
		note("ask %d: %d %lu", at, done, done ? 0 : error);
		note(" %d\n", from_font[0] == 0xcc && from_font[1] == 0xcc);
	}
}

void raven_entry(void)
{
	const HMODULE library = GetModuleHandleW(L"gdi32.dll");
	const HDC canvas = CreateCompatibleDC(NULL);
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	short_info = (void *)GetProcAddress(library, "GdiRealizationInfo");
	long_info = (void *)GetProcAddress(library, "GetFontRealizationInfo");
	about_file = (void *)GetProcAddress(library, "GetFontFileInfo");
	file_data = (void *)GetProcAddress(library, "GetFontFileData");
	note("there %d %d", short_info != NULL, long_info != NULL);
	note(" %d %d\n", about_file != NULL, file_data != NULL);
	for (int kind = 0; kind < 3; ++kind) {
		const HFONT font = CreateFontW(-20, 0, 0, 0, kind == 1 ? FW_BOLD : FW_NORMAL, kind == 2, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, 0, 0, L"Arial");
		const HGDIOBJ old = SelectObject(canvas, font);
		note("font %d\n", kind);
		if (short_info && long_info)
			show_numbers(canvas);
		if (about_file && file_data)
			show_file(canvas);
		SelectObject(canvas, old);
		DeleteObject(font);
	}
	DeleteDC(canvas);
	measured_end();
}
