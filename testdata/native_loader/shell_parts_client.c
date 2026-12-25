/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Parts of the shell programs take from shell32.dll: names of files and links, menus put together, pages of other programs and settings. */
#define COBJMACROS
#include <windows.h>
#include <prsht.h>
#include <shlobj.h>
#include <shlwapi.h>
#include "measured_lines.h"
#include "shell_parts_answers.inc"

static HMODULE shell;
static WCHAR folder[MAX_PATH];

static void *call(const char *name)
{
	void *found = (void *)GetProcAddress(shell, name);
	if (!found)
		note("%s is missing\n", name);
	return found;
}

/* The end of a path after the folder of the test. */
static const WCHAR *after(const WCHAR *path)
{
	const int length = lstrlenW(folder);
	return StrCmpNIW(path, folder, length) ? path : path + length;
}

static void put(const WCHAR *name)
{
	WCHAR path[MAX_PATH];
	lstrcpyW(path, folder);
	lstrcatW(path, name);
	CloseHandle(CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
}

static void take(const WCHAR *name)
{
	WCHAR path[MAX_PATH];
	lstrcpyW(path, folder);
	lstrcatW(path, name);
	SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
	if (!DeleteFileW(path))
		RemoveDirectoryW(path);
}

#ifndef SHOW_LINES
/* Newer versions of Windows only have the names, which old programs still ask for. */
static BOOL texts(void)
{
	int (WINAPI *const wide)(LPCWSTR, LPCWSTR, int) = call("StrNCmpW");
	int (WINAPI *const narrow)(LPCSTR, LPCSTR, int) = call("StrNCmpIA");
	LPWSTR (WINAPI *const copy)(LPWSTR, LPCWSTR, int) = call("StrNCpyW");
	WCHAR out[8] = L"#######";
	return wide && narrow && copy && !wide(L"abc", L"abd", 2) && wide(L"abc", L"abd", 3) < 0 && wide(L"b", L"a", 1) > 0 && !narrow("ABc", "abd", 2) &&
		narrow("ABc", "abd", 3) < 0 && copy(out, L"longer", 4) == out && !lstrcmpW(out, L"lon");
}
#endif

static void paths(void)
{
	void (WINAPI *const whole)(LPWSTR) = call("PathQualify");
	int (WINAPI *const resolve)(LPWSTR, PZPCWSTR, UINT) = call("PathResolve");
	BOOL (WINAPI *const unique)(LPWSTR, UINT, LPCWSTR, LPCWSTR, LPCWSTR) = call("PathMakeUniqueName");
	BOOL (WINAPI *const share)(HWND, LPWSTR, UINT) = call("SHValidateUNC");
	static const WCHAR *const names[] = {L"a.txt", L"tool", L"missing", L"in\\b.txt", L"C:\\Windows", L"notepad", L"notepad.exe", L"in\\tool", L"C:\\no\\where", L"http://a.b/c"};
	static const UINT ways[] = {0, PRF_VERIFYEXISTS, PRF_TRYPROGRAMEXTENSIONS, PRF_VERIFYEXISTS | PRF_FIRSTDIRDEF, PRF_TRYPROGRAMEXTENSIONS | PRF_FIRSTDIRDEF};
	const WCHAR *const folders[] = {folder, NULL};
	WCHAR text[MAX_PATH];
	SetCurrentDirectoryW(folder);
	if (whole) {
		lstrcpyW(text, L"in\\..\\x.txt");
		whole(text);
		note("whole [%S]", after(text));
		lstrcpyW(text, L"C:\\a\\.\\b");
		whole(text);
		note(" [%S]\n", text);
	}
	for (int way = 0; resolve && way < (int)ARRAYSIZE(ways); ++way)
		for (int index = 0; index < (int)ARRAYSIZE(names); ++index) {
			/* Without an extension a machine may have something of this name. */
			if (!ways[way] && index == 5)
				continue;
			lstrcpyW(text, names[index]);
			const int answer = resolve(text, (PZPCWSTR)folders, ways[way]);
			CharLowerW(text);
			note("resolve %x %d: %d [%S]\n", ways[way], index, answer, after(text));
		}
	if (unique) {
		static const struct {
			const WCHAR *small, *large;
			UINT room;
		} cases[] = {{NULL, L"New file.txt", MAX_PATH}, {NULL, L"a.txt", MAX_PATH}, {NULL, L"a (1).txt", MAX_PATH}, {NULL, L"a (3).txt", MAX_PATH}, {L"SHORT.TXT", NULL, MAX_PATH},
			{NULL, L"a.txt", 10}, {L"a.txt", NULL, MAX_PATH}, {NULL, L"in", MAX_PATH}};
		for (int index = 0; index < (int)ARRAYSIZE(cases); ++index) {
			lstrcpyW(text, L"#");
			const BOOL made = unique(text, cases[index].room, cases[index].small, cases[index].large, folder);
			note("unique %d: %d [%S]\n", index, made, after(text));
		}
	}
	if (share) {
		lstrcpyW(text, L"C:\\Windows");
		note("share %d\n", share(NULL, text, 0));
	}
}

static void links(void)
{
	BOOL (WINAPI *const wide)(LPCWSTR, LPCWSTR, LPWSTR, BOOL *, UINT) = call("SHGetNewLinkInfoW");
	BOOL (WINAPI *const narrow)(LPCSTR, LPCSTR, LPSTR, BOOL *, UINT) = call("SHGetNewLinkInfoA");
	static const WCHAR *const names[] = {L"a.txt", L"in", L"old.lnk", L"missing.exe", L"C:\\", L"page.url"};
	static const UINT ways[] = {0, SHGNLI_PREFIXNAME, SHGNLI_NOUNIQUE, SHGNLI_NOLNK};
	if (!wide || !narrow)
		return;
	for (int way = 0; way < (int)ARRAYSIZE(ways); ++way)
		for (int index = 0; index < (int)ARRAYSIZE(names); ++index) {
			WCHAR target[MAX_PATH], out[MAX_PATH] = L"#";
			BOOL copied = 7;
			PathCombineW(target, folder, names[index]);
			const BOOL made = wide(target, folder, out, &copied, ways[way]);
			/* A drive has a name of its own on every machine. */
			const WCHAR *drive = index == 4 ? StrStrW(out, L" (C") : NULL;
			note("link %x %d: %d copy %d [%S]\n", ways[way], index, made, copied, drive ? drive : after(out));
		}
	char where[MAX_PATH], out[MAX_PATH] = "";
	BOOL copied = 7;
	WideCharToMultiByte(CP_ACP, 0, folder, -1, where, MAX_PATH, NULL, NULL);
	note("narrow %d", narrow("C:\\Windows\\win.ini", where, out, &copied, 0));
	note(" %d [%s]\n", copied, PathFindFileNameA(out));
}

static void localized(void)
{
	HRESULT (WINAPI *const get)(LPCWSTR, LPWSTR, UINT, int *) = call("SHGetLocalizedName");
	HRESULT (WINAPI *const set)(LPCWSTR, LPCWSTR, int) = call("SHSetLocalizedName");
	HRESULT (WINAPI *const drop)(LPCWSTR) = call("SHRemoveLocalizedName");
	static const WCHAR *const names[] = {L"a.txt", L"in", L"missing"};
	if (!get || !set || !drop)
		return;
	for (int index = 0; index < (int)ARRAYSIZE(names); ++index) {
		WCHAR path[MAX_PATH], module[MAX_PATH] = L"#";
		int id = 7;
		PathCombineW(path, folder, names[index]);
		note("named %d: %x", index, get(path, module, MAX_PATH, &id));
		note(" %d", id);
		note(" set %x", set(path, L"%SystemRoot%\\system32\\shell32.dll", 4112));
		note(" get %x", get(path, module, MAX_PATH, &id));
		note(" %d [%S]", id, PathFindFileNameW(module));
		note(" small %x", get(path, module, 4, &id));
		note(" drop %x", drop(path));
		note(" get %x\n", get(path, module, MAX_PATH, &id));
	}
}

/* ---- menus ---- */
