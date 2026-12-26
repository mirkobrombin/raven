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

static void settings(void)
{
	BOOL (WINAPI *const query)(DWORD, HANDLE, PCWSTR, PCWSTR, PWSTR, SIZE_T, SIZE_T *) = call("QueryActCtxSettingsW");
	static const char manifest[] = "<?xml version='1.0' encoding='UTF-8' standalone='yes'?>\n"
		"<assembly xmlns='urn:schemas-microsoft-com:asm.v1' manifestVersion='1.0'>\n"
		"<assemblyIdentity type='win32' name='Raven.Settings' version='1.0.0.0' processorArchitecture='*'/>\n"
		"<application xmlns='urn:schemas-microsoft-com:asm.v3'><windowsSettings>\n"
		"<dpiAware xmlns='http://schemas.microsoft.com/SMI/2005/WindowsSettings'>true/pm</dpiAware>\n"
		"<autoElevate xmlns='http://schemas.microsoft.com/SMI/2005/WindowsSettings'> false </autoElevate>\n"
		"<dpiAwareness xmlns='http://schemas.microsoft.com/SMI/2016/WindowsSettings'>PerMonitorV2, PerMonitor</dpiAwareness>\n"
		"<longPathAware xmlns='http://schemas.microsoft.com/SMI/2016/WindowsSettings'>true</longPathAware>\n"
		"<printerDriverIsolation xmlns='http://schemas.microsoft.com/SMI/2011/WindowsSettings'>true</printerDriverIsolation>\n"
		"</windowsSettings></application></assembly>\n";
	static const struct {
		const WCHAR *space, *name;
	} wanted[] = {{NULL, L"dpiAware"}, {WS2005, L"dpiAware"}, {WS2005, L"DPIAWARE"}, {WS2016, L"dpiAware"}, {WS2016, L"dpiAwareness"}, {WS2016, L"longPathAware"}, {NULL, L"longPathAware"},
		{WS2011, L"printerDriverIsolation"}, {NULL, L"autoElevate"}, {NULL, L"disableTheming"}, {L"http://example.org", L"dpiAware"}, {NULL, L"noSuchSetting"}};
	WCHAR path[MAX_PATH], text[64];
	if (!query)
		return;
	GetTempPathW(MAX_PATH, path);
	lstrcatW(path, L"raven-settings.manifest");
	if (!write_file(path, manifest))
		note("no manifest\n");
	ACTCTXW request = {.cbSize = sizeof request, .lpSource = path};
	const HANDLE context = CreateActCtxW(&request);
	note("context %d\n", context != INVALID_HANDLE_VALUE);
	for (int index = 0; index < (int)ARRAYSIZE(wanted); ++index) {
		SIZE_T needed = 77;
		*text = 0;
		SetLastError(0);
		const BOOL done = query(0, context, wanted[index].space, wanted[index].name, text, ARRAYSIZE(text), &needed);
		note("setting %d: %d %u", index, done, done ? 0 : GetLastError());
		note(" [%S] %d\n", text, (int)needed);
	}
	SIZE_T needed = 77;
	SetLastError(0);
	note("small %d", query(0, context, NULL, L"dpiAware", text, 3, &needed));
	note(" %u %d", GetLastError(), (int)needed);
	SetLastError(0);
	note(" size %d", query(0, context, NULL, L"dpiAware", NULL, 0, &needed));
	note(" %u %d", GetLastError(), (int)needed);
	SetLastError(0);
	note(" flags %d", query(1, context, NULL, L"dpiAware", text, 64, NULL));
	note(" %u", GetLastError());
	SetLastError(0);
	note(" program %d", query(0, NULL, NULL, L"dpiAware", text, 64, NULL));
	note(" %u\n", GetLastError());
	ReleaseActCtx(context);
	DeleteFileW(path);
}

static void files(void)
{
	BOOL (WINAPI *const info)(DWORD, PCWSTR, PFILEMUIINFO, DWORD *) = call("GetFileMUIInfo");
	BOOL (WINAPI *const place)(DWORD, PCWSTR, PWSTR, PULONG, PWSTR, PULONG, PULONGLONG) = call("GetFileMUIPath");
	WCHAR program[MAX_PATH], language[16] = L"", found[MAX_PATH] = L"";
	BYTE room[4096];
	GetModuleFileNameW(NULL, program, MAX_PATH);
	if (info) {
		FILEMUIINFO *const told = (FILEMUIINFO *)room;
		DWORD size = sizeof room;
		told->dwSize = sizeof room;
		told->dwVersion = MUI_FILEINFO_VERSION;
		SetLastError(0);
		note("file %d", info(MUI_QUERY_TYPE | MUI_QUERY_CHECKSUM | MUI_QUERY_LANGUAGE_NAME | MUI_QUERY_RESOURCE_TYPES, program, told, &size));
		note(" %u type %u size %d", GetLastError(), told->dwFileType, size == sizeof room);
		note(" checksum %d type at %d", told->pChecksum[0] != 0 || told->pChecksum[1] != 0, (int)told->dwTypeIDMainOffset);
		size = told->dwSize = 8;
		SetLastError(0);
		note(" small %d", info(MUI_QUERY_TYPE, program, told, &size));
		note(" %u", GetLastError());
		size = told->dwSize = sizeof room;
		SetLastError(0);
		note(" missing %d", info(MUI_QUERY_TYPE, L"C:\\no such file.dll", told, &size));
		note(" %u\n", GetLastError());
	}
	if (place) {
		ULONG letters = ARRAYSIZE(language), path = ARRAYSIZE(found);
		ULONGLONG next = 0;
		SetLastError(0);
		note("place %d", place(MUI_USER_PREFERRED_UI_LANGUAGES, program, language, &letters, found, &path, &next));
		note(" %u [%S] [%S]", GetLastError(), language, found);
		next = 0;
		SetLastError(0);
		note(" missing %d", place(MUI_USER_PREFERRED_UI_LANGUAGES, L"C:\\no such file.dll", language, &letters, found, &path, &next));
		note(" %u", GetLastError());
		SetLastError(0);
		note(" wrong %d", place(MUI_USER_PREFERRED_UI_LANGUAGES, NULL, language, &letters, found, &path, &next));
		note(" %u\n", GetLastError());
	}
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	kernel = GetModuleHandleW(L"kernel32.dll");
	versions();
	settings();
	files();
	measured_end();
	return 0;
}
