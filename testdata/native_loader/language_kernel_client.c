/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The versions of the sorting rules, which letters they know, where the languages of a file are, and the settings a manifest gives. */
#include <windows.h>
#include "measured_lines.h"
#include "language_kernel_answers.inc"

#define WS2005 L"http://schemas.microsoft.com/SMI/2005/WindowsSettings"
#define WS2016 L"http://schemas.microsoft.com/SMI/2016/WindowsSettings"
#define WS2011 L"http://schemas.microsoft.com/SMI/2011/WindowsSettings"

static HMODULE kernel;

static void *call(const char *name)
{
	void *found = (void *)GetProcAddress(kernel, name);
	if (!found)
		note("%s is missing\n", name);
	return found;
}

static void versions(void)
{
	BOOL (WINAPI *const old)(DWORD, LCID, NLSVERSIONINFO *) = call("GetNLSVersion");
	BOOL (WINAPI *const by_name)(DWORD, LPCWSTR, NLSVERSIONINFOEX *) = call("GetNLSVersionEx");
	DWORD (WINAPI *const right)(DWORD, LPCWSTR, NLSVERSIONINFOEX *) = call("IsValidNLSVersion");
	BOOL (WINAPI *const known)(DWORD, DWORD, NLSVERSIONINFO *, LPCWSTR, int) = call("IsNLSDefinedString");
	static const WCHAR *const places[] = {L"en-US", L"it-IT", L"", NULL, L"no-such-place", L"en"};
	static const WCHAR *const texts[] = {L"abc", L"\x0378", L"a\xd800", L"\xd83d\xde00", L"\xe000", L"", L"\x00ad", L"\xffff"};
	NLSVERSIONINFOEX found = {sizeof found};
	for (int index = 0; by_name && index < (int)ARRAYSIZE(places); ++index) {
		NLSVERSIONINFOEX info = {sizeof info};
		SetLastError(0);
		const BOOL done = by_name(COMPARE_STRING, places[index], &info);
		note("version %d: %d %u", index, done, done ? 0 : GetLastError());
		note(" %x %x %x", info.dwNLSVersion, info.dwDefinedVersion, info.dwEffectiveId);
		note(" %x\n", info.guidCustomVersion.Data1);
		if (!index)
			found = info;
		if (right)
			note(" valid %u\n", right(COMPARE_STRING, places[index], &info));
	}
	if (by_name) {
		NLSVERSIONINFOEX small = {sizeof(NLSVERSIONINFO)}, wrong = {4};
		note("small %d", by_name(COMPARE_STRING, L"en-US", &small));
		note(" %d", small.dwNLSVersion == found.dwNLSVersion);
		SetLastError(0);
		note(" wrong %d", by_name(COMPARE_STRING, L"en-US", &wrong));
		note(" %u", GetLastError());
		SetLastError(0);
		note(" other %d", by_name(2, L"en-US", &small));
		note(" %u\n", GetLastError());
	}
	if (old) {
		NLSVERSIONINFO info = {sizeof info};
		note("old %d", old(COMPARE_STRING, 0x409, &info));
		note(" %d", info.dwNLSVersion == found.dwNLSVersion);
		SetLastError(0);
		note(" no place %d", old(COMPARE_STRING, 0x9999, &info));
		note(" %u\n", GetLastError());
	}
	if (right) {
		found.dwNLSVersion += 0x100;
		note("later version %u", right(COMPARE_STRING, L"en-US", &found));
		found.dwNLSVersion = 0x00060101;
		note(" old version %u", right(COMPARE_STRING, L"en-US", &found));
		found.dwNLSVersion = 0;
		note(" none %u\n", right(COMPARE_STRING, L"en-US", &found));
	}
	for (int index = 0; known && index < (int)ARRAYSIZE(texts); ++index) {
		SetLastError(0);
		note("known %d: %d", index, known(COMPARE_STRING, 0, NULL, texts[index], -1));
		note(" %u", GetLastError());
		SetLastError(0);
		note(" one %d", known(COMPARE_STRING, 0, NULL, texts[index], 1));
		note(" %u\n", GetLastError());
	}
}

static BOOL write_file(const WCHAR *path, const char *text)
{
	DWORD done = 0;
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	WriteFile(file, text, (DWORD)lstrlenA(text), &done, NULL);
	CloseHandle(file);
	return done > 0;
}
