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

static void links(void)
{
	static const WCHAR *const paths[] = {L"C:\\Windows\\notepad.exe", L"C:\\\x4e00\\at.all", L"C:/Windows/system.ini", L"c:\\windows\\..\\windows", L"C:",
		L"", L"Q:\\file"};
	BYTE *made[ARRAYSIZE(paths)] = {NULL};
	const HMODULE library = LoadLibraryW(L"linkinfo.dll");
	create = (void *)GetProcAddress(library, "CreateLinkInfoW");
	valid = (void *)GetProcAddress(library, "IsValidLinkInfo");
	part = (void *)GetProcAddress(library, "GetLinkInfoData");
	resolve = (void *)GetProcAddress(library, "ResolveLinkInfoW");
	resolve_narrow = (void *)GetProcAddress(library, "ResolveLinkInfoA");
	destroy = (void *)GetProcAddress(library, "DestroyLinkInfo");
	referents = (void *)GetProcAddress(library, "CompareLinkInfoReferents");
	volumes = (void *)GetProcAddress(library, "CompareLinkInfoVolumes");
	canonical = (void *)GetProcAddress(library, "GetCanonicalPathInfoW");
	disconnect = (void *)GetProcAddress(library, "DisconnectLinkInfo");
	for (int at = 0; at < (int)ARRAYSIZE(paths); ++at)
		one_link(paths[at], &made[at]);
	for (int one = 0; one < (int)ARRAYSIZE(paths); ++one) {
		if (!made[one])
			continue;
		for (int other = 0; other < (int)ARRAYSIZE(paths); ++other)
			if (made[other]) {
				const int same = referents(made[one], made[other]), volume = volumes(made[one], made[other]);
				note(" %d/%d", same, volume);
			}
		note("\n");
	}
	static const WCHAR *const more[] = {L"C:\\Windows\\..\\x", L"C:", L"", L"C:\\"};
	for (int at = 0; at < (int)ARRAYSIZE(more); ++at) {
		WCHAR whole[MAX_PATH] = L"-", root[MAX_PATH] = L"-";
		DWORD flags = 77;
		LPWSTR rest = NULL;
		SetLastError(0);
		const BOOL done = canonical(more[at], whole, &flags, root, &rest);
		const DWORD error = GetLastError();
		note("path %d: %d %u %ls flags %x root %ls rest %d\n", at, done, (UINT)error, whole, (UINT)flags, root, rest ? (int)(rest - whole) : -1);
	}
	SetLastError(0);
	const BOOL gone = disconnect(made[0]);
	const DWORD error = GetLastError();
	note("disconnected %d %u\n", gone, (UINT)error);
	for (int at = 0; at < (int)ARRAYSIZE(paths); ++at)
		if (made[at])
			destroy(made[at]);
}

static void streaming(void)
{
	static const char *const calls[] = {"KsCreatePin", "KsCreateAllocator", "KsCreateClock", "KsCreateTopologyNode"};
	const HMODULE library = LoadLibraryW(L"ksuser.dll");
	WCHAR folder[MAX_PATH];
	GetTempPathW(MAX_PATH, folder);
	const HANDLE handles[] = {NULL, INVALID_HANDLE_VALUE,
		CreateFileW(folder, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL), GetCurrentProcess()};
	for (int call = 0; call < (int)ARRAYSIZE(calls); ++call)
		for (int which = 0; which < (int)ARRAYSIZE(handles); ++which) {
			static DWORD data[64];
			HANDLE made = (HANDLE)0x55;
			DWORD result;
			void *const function = (void *)GetProcAddress(library, calls[call]);
			ZeroMemory(data, sizeof data);
			if (call == 0 || call == 3) {
				/* The size of the format that follows the description of a pin. */
				data[12] = 80;
				result = ((DWORD (WINAPI *)(HANDLE, void *, ACCESS_MASK, HANDLE *))function)(handles[which], data, GENERIC_READ, &made);
			} else
				result = ((DWORD (WINAPI *)(HANDLE, void *, HANDLE *))function)(handles[which], data, &made);
			note("%s %d: %x made %d\n", calls[call], which, (UINT)result, made != INVALID_HANDLE_VALUE);
		}
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	links();
	streaming();
	measured_end();
}
