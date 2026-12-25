/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Calls of kernel32 few programs make, found by name because import libraries leave most of them out. */
#include <windows.h>
#include <tlhelp32.h>
#include "measured_lines.h"
#include "rare_kernel_answers.inc"

static HMODULE kernel;

/* Newer versions of Windows leave some out for one width or both. */
static void *call(const char *name)
{
	void *found = (void *)GetProcAddress(kernel, name);
	if (!found)
		note("%s is missing\n", name);
	return found;
}

static void texts(void)
{
	int (WINAPI *const fold)(DWORD, LPCSTR, int, LPSTR, int) = call("FoldStringA");
	int (WINAPI *const prepare)(DWORD, LPCWSTR, int, LPWSTR, int) = call("IdnToNameprepUnicode");
	BOOL (WINAPI *const computer)(LPCWSTR, LPWSTR, LPDWORD) = call("DnsHostnameToComputerNameW");
	BOOL (WINAPI *const legal)(LPCWSTR, LPSTR, DWORD, PBOOL, PBOOL) = call("CheckNameLegalDOS8Dot3W");
	static const WCHAR *const hosts[] = {L"machine", L"Machine.example.org", L"a-very-long-machine-name", L"", L"under_score"};
	static const WCHAR *const names[] = {L"a.txt", L"LONGNAME.TXT", L"longername.txt", L"a.text", L"two words.txt", L"a b.txt", L"a.b.c", L".txt", L"a.", L"a+b.txt", L"plain", L"A;B"};
	char out[64] = "";
	WCHAR wide[64] = L"";
	if (fold) {
		int size = fold(MAP_FOLDDIGITS, "a\xb2" "1", -1, out, 64);
		note("fold %d [%s]", size, out);
		note(" sized %d", fold(MAP_FOLDDIGITS, "abc", 3, NULL, 0));
		SetLastError(0);
		size = fold(MAP_FOLDDIGITS, "abc", 3, out, 2);
		note(" small %d %u", size, GetLastError());
		SetLastError(0);
		size = fold(0, "abc", 3, out, 64);
		note(" no way %d %u\n", size, GetLastError());
	}
	if (prepare) {
		const int size = prepare(0, L"ExAmple.ORG", -1, wide, 64);
		note("prepared %d [%S]\n", size, wide);
	}
	for (int index = 0; computer && index < (int)ARRAYSIZE(hosts); ++index) {
		DWORD size = 64;
		*wide = 0;
		SetLastError(0);
		const BOOL done = computer(hosts[index], wide, &size);
		note("computer %d: %d %u", index, done, done ? 0 : GetLastError());
		note(" %u [%S]", size, wide);
		size = 3;
		SetLastError(0);
		note(" small %d", computer(hosts[index], wide, &size));
		note(" %u\n", size);
	}
	for (int index = 0; legal && index < (int)ARRAYSIZE(names); ++index) {
		BOOL blanks = 7, right = 7;
		const BOOL done = legal(names[index], out, 64, &blanks, &right);
		note("legal %d: %d blanks %d right %d\n", index, done, blanks, right);
	}
}

static void environment(void)
{
	BOOL (WINAPI *const set)(LPWSTR) = call("SetEnvironmentStringsW");
	WCHAR text[64] = L"";
	if (!set)
		return;
	WCHAR *const before = GetEnvironmentStringsW();
	SetEnvironmentVariableW(L"RAVEN_OLD", L"1");
	note("environment %d", set((WCHAR *)L"RAVEN_NEW=two\0RAVEN_LONG=a=b\0"));
	note(" %u", GetEnvironmentVariableW(L"RAVEN_NEW", text, 64));
	note(" [%S]", text);
	note(" %u", GetEnvironmentVariableW(L"RAVEN_LONG", text, 64));
	note(" [%S] old %u", text, GetEnvironmentVariableW(L"RAVEN_OLD", text, 64));
	note(" back %d", set(before));
	note(" %u\n", GetEnvironmentVariableW(L"RAVEN_NEW", text, 64));
	FreeEnvironmentStringsW(before);
}
