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

static void memory(void)
{
	HANDLE (WINAPI *const numa)(HANDLE, LPSECURITY_ATTRIBUTES, DWORD, DWORD, DWORD, LPCWSTR, DWORD) = call("CreateFileMappingNumaW");
	LPVOID (WINAPI *const view)(HANDLE, DWORD, DWORD, DWORD, SIZE_T, LPVOID, DWORD) = call("MapViewOfFileExNuma");
	UINT (WINAPI *const written)(DWORD, PVOID, SIZE_T, PVOID *, ULONG_PTR *, ULONG *) = call("GetWriteWatch");
	UINT (WINAPI *const reset)(LPVOID, SIZE_T) = call("ResetWriteWatch");
	BOOL (WINAPI *const read)(DWORD, LPCVOID, LPVOID, SIZE_T, SIZE_T *) = call("Toolhelp32ReadProcessMemory");
	if (numa && view) {
		const HANDLE mapping = numa(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 8192, NULL, 0);
		int *const at = view(mapping, FILE_MAP_WRITE, 0, 0, 0, NULL, 0);
		note("mapping %d view %d", mapping != NULL, at != NULL);
		*at = 5;
		note(" %d\n", *at);
		UnmapViewOfFile(at);
		CloseHandle(mapping);
	}
	if (written && reset) {
		char *const room = VirtualAlloc(NULL, 16384, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
		void *pages[8];
		ULONG_PTR count = 8;
		ULONG page = 0;
		note("watched %d", room != NULL);
		room[5000] = 1;
		const UINT answer = written(0, room, 16384, pages, &count, &page);
		BOOL found = FALSE;
		for (ULONG_PTR index = 0; index < count; ++index)
			found |= pages[index] == room + 4096;
		note(" %u found %d page %u reset %u\n", answer, found, page, reset(room, 16384));
		VirtualFree(room, 0, MEM_RELEASE);
	}
	if (read) {
		static const int number = 77;
		int copy = 0;
		SIZE_T done = 0;
		note("read %d", read(0, &number, &copy, sizeof copy, &done));
		note(" %d %d", copy, (int)done);
		copy = 0;
		note(" by number %d", read(GetCurrentProcessId(), &number, &copy, sizeof copy, &done));
		note(" %d\n", copy);
	}
}

static void ports(void)
{
	BOOL (WINAPI *const usual)(LPCWSTR, LPCOMMCONFIG, LPDWORD) = call("GetDefaultCommConfigW");
	BOOL (WINAPI *const get)(HANDLE, LPCOMMCONFIG, LPDWORD) = call("GetCommConfig");
	COMMCONFIG config = {0};
	DWORD size = sizeof config;
	if (!usual || !get)
		return;
	SetLastError(0);
	note("port of no handle %d", get(NULL, &config, &size));
	note(" %u\n", GetLastError());
}

static void others(void)
{
	BOOL (WINAPI *const quota)(PDWORD, PDWORD) = call("GetSystemRegistryQuota");
	BOOL (WINAPI *const idle)(PULONG, PULONG64) = call("QueryIdleProcessorCycleTime");
	BOOL (WINAPI *const names)(LPCSTR, LPSTR, DWORD, PDWORD) = call("GetVolumePathNamesForVolumeNameA");
	int (WINAPI *const length)(LPCSTR) = call("lstrlen");
	DWORD allowed = 0, used = 0;
	ULONG size = 0;
	if (quota)
		note("quota %d\n", quota(&allowed, &used));
	if (idle) {
		SYSTEM_INFO info;
		GetSystemInfo(&info);
		note("idle %d", idle(&size, NULL));
		note(" %d\n", size == info.dwNumberOfProcessors * 8);
	}
	if (names) {
		char volume[64] = "", paths[64] = "";
		DWORD needed = 0;
		GetVolumeNameForVolumeMountPointA("C:\\", volume, 64);
		note("volume %d", names(volume, paths, 64, &needed));
		note(" [%s] %u", paths, needed);
		SetLastError(0);
		note(" small %d", names(volume, paths, 2, &needed));
		note(" %u\n", GetLastError());
	}
	if (length)
		note("length %d\n", length("four"));
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	kernel = GetModuleHandleW(L"kernel32.dll");
	texts();
	environment();
	memory();
	ports();
	others();
	measured_end();
	return 0;
}
