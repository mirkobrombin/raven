/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbccp32 component: installing drivers and translators, and taking them away again. */
#include "installer.h"

/* ---- what is counted ---- */

static DWORD usage_of(const WCHAR *section)
{
	WCHAR path[512];
	DWORD count = 0, bytes = sizeof count;
	lstrcpyW(path, DRIVERS L"\\");
	lstrcpynW(path + lstrlenW(path), section, ARRAYSIZE(path) - lstrlenW(path));
	return RegGetValueW(HKEY_LOCAL_MACHINE, path, L"UsageCount", RRF_RT_REG_DWORD, NULL, &count, &bytes) ? 0 : count;
}

static BOOL set_usage(const WCHAR *section, DWORD count)
{
	WCHAR path[512];
	HKEY open;
	LSTATUS status;
	lstrcpyW(path, DRIVERS L"\\");
	lstrcpynW(path + lstrlenW(path), section, ARRAYSIZE(path) - lstrlenW(path));
	if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_WRITE, NULL, &open, NULL))
		return FALSE;
	status = RegSetValueExW(open, L"UsageCount", 0, REG_DWORD, (const BYTE *)&count, sizeof count);
	RegCloseKey(open);
	return !status;
}

/* ---- installing ---- */

static BOOL is_library(const WCHAR *name)
{
	return !lstrcmpiW(name, L"Driver") || !lstrcmpiW(name, L"Setup") || !lstrcmpiW(name, L"Translator");
}

/* A list is the name of the component and then "keyword=value" for each thing to write about it. */
static BOOL install(const WCHAR *kind, const WCHAR *list, const WCHAR *from, WCHAR *out, WORD room, WORD *length, WORD request, DWORD *usage)
{
	WCHAR folder[MAX_PATH], value[MAX_PATH];
	const WCHAR *at;
	DWORD count;
	clear_errors();
	if (request != ODBC_INSTALL_INQUIRY && request != ODBC_INSTALL_COMPLETE)
		return refuse(ODBC_ERROR_INVALID_REQUEST_TYPE);
	if (!list || !list[0])
		return refuse(ODBC_ERROR_INVALID_NAME);
	if (from && from[0])
		lstrcpynW(folder, from, MAX_PATH);
	else
		GetSystemDirectoryW(folder, MAX_PATH);
	if (length)
		*length = (WORD)lstrlenW(folder);
	if (out && room)
		lstrcpynW(out, folder, room);
	if (out && lstrlenW(folder) >= room)
		return refuse(ODBC_ERROR_OUTPUT_STRING_TRUNCATED);
	count = usage_of(list);
	if (request == ODBC_INSTALL_INQUIRY) {
		if (usage)
			*usage = count;
		return TRUE;
	}
	for (at = list + lstrlenW(list) + 1; *at; at += lstrlenW(at) + 1) {
		const WCHAR *mark = at;
		WCHAR name[80];
		while (*mark && *mark != '=')
			++mark;
		if (!*mark || mark == at || mark - at >= (int)ARRAYSIZE(name))
			return refuse(ODBC_ERROR_INVALID_KEYWORD_VALUE);
		lstrcpynW(name, at, (int)(mark - at) + 1);
		lstrcpynW(value, mark + 1, MAX_PATH);
		/* Libraries are given by name and written with their folder. */
		if (is_library(name) && value[0] != '\\' && value[1] != ':' && lstrlenW(folder) + lstrlenW(value) + 2 < MAX_PATH) {
			lstrcpyW(value, folder);
			if (value[lstrlenW(value) - 1] != '\\')
				lstrcatW(value, L"\\");
			lstrcatW(value, mark + 1);
		}
		if (!write_text(HKEY_LOCAL_MACHINE, DRIVERS, list, name, value))
			return refuse(ODBC_ERROR_WRITING_SYSINFO_FAILED);
	}
	if (!write_text(HKEY_LOCAL_MACHINE, DRIVERS, kind, list, L"Installed"))
		return refuse(ODBC_ERROR_WRITING_SYSINFO_FAILED);
	if (!set_usage(list, ++count))
		return refuse(ODBC_ERROR_USAGE_UPDATE_FAILED);
	if (usage)
		*usage = count;
	return TRUE;
}

static BOOL install_narrow(const WCHAR *kind, const char *list, const char *from, char *out, WORD room, WORD *length, WORD request, DWORD *usage)
{
	WCHAR *const wide_list = widen_list(list), *const wide_from = widen(from), folder[MAX_PATH];
	BOOL done = install(kind, wide_list, wide_from, folder, MAX_PATH, NULL, request, usage);
	if (done && !narrow_into(folder, lstrlenW(folder), out, room, length))
		done = refuse(ODBC_ERROR_OUTPUT_STRING_TRUNCATED);
	free_memory(wide_list);
	free_memory(wide_from);
	return done;
}

#define KIND_DRIVERS L"ODBC Drivers"
#define KIND_TRANSLATORS L"ODBC Translators"

BOOL WINAPI SQLInstallDriverExW(LPCWSTR driver, LPCWSTR from, LPWSTR out, WORD room, WORD *length, WORD request, LPDWORD usage)
{
	return install(KIND_DRIVERS, driver, from, out, room, length, request, usage);
}

BOOL WINAPI SQLInstallDriverEx(LPCSTR driver, LPCSTR from, LPSTR out, WORD room, WORD *length, WORD request, LPDWORD usage)
{
	return install_narrow(KIND_DRIVERS, driver, from, out, room, length, request, usage);
}

BOOL WINAPI SQLInstallTranslatorExW(LPCWSTR translator, LPCWSTR from, LPWSTR out, WORD room, WORD *length, WORD request, LPDWORD usage)
{
	return install(KIND_TRANSLATORS, translator, from, out, room, length, request, usage);
}

BOOL WINAPI SQLInstallTranslatorEx(LPCSTR translator, LPCSTR from, LPSTR out, WORD room, WORD *length, WORD request, LPDWORD usage)
{
	return install_narrow(KIND_TRANSLATORS, translator, from, out, room, length, request, usage);
}

/* The older calls took the component out of a file of descriptions, which nobody ships any more, or the same list without one. */
BOOL WINAPI SQLInstallDriverW(LPCWSTR file, LPCWSTR driver, LPWSTR out, WORD room, WORD *length)
{
	if (!file)
		return install(KIND_DRIVERS, driver, NULL, out, room, length, ODBC_INSTALL_COMPLETE, NULL);
	clear_errors();
	return refuse(ODBC_ERROR_INVALID_INF);
}

BOOL WINAPI SQLInstallDriver(LPCSTR file, LPCSTR driver, LPSTR out, WORD room, WORD *length)
{
	if (!file)
		return install_narrow(KIND_DRIVERS, driver, NULL, out, room, length, ODBC_INSTALL_COMPLETE, NULL);
	clear_errors();
	return refuse(ODBC_ERROR_INVALID_INF);
}

BOOL WINAPI SQLInstallTranslatorW(LPCWSTR file, LPCWSTR translator, LPCWSTR from, LPWSTR out, WORD room, WORD *length, WORD request, LPDWORD usage)
{
	if (!file)
		return install(KIND_TRANSLATORS, translator, from, out, room, length, request, usage);
	clear_errors();
	return refuse(ODBC_ERROR_INVALID_INF);
}

BOOL WINAPI SQLInstallTranslator(LPCSTR file, LPCSTR translator, LPCSTR from, LPSTR out, WORD room, WORD *length, WORD request, LPDWORD usage)
{
	if (!file)
		return install_narrow(KIND_TRANSLATORS, translator, from, out, room, length, request, usage);
	clear_errors();
	return refuse(ODBC_ERROR_INVALID_INF);
}

BOOL WINAPI SQLInstallODBCW(HWND owner, LPCWSTR file, LPCWSTR from, LPCWSTR drivers)
{
	(void)owner, (void)file, (void)from, (void)drivers;
	clear_errors();
	return refuse(ODBC_ERROR_INVALID_INF);
}

BOOL WINAPI SQLInstallODBC(HWND owner, LPCSTR file, LPCSTR from, LPCSTR drivers)
{
	(void)file, (void)from, (void)drivers;
	return SQLInstallODBCW(owner, NULL, NULL, NULL);
}

/* The manager itself is always there; installers learn its folder and count themselves. */
BOOL WINAPI SQLInstallDriverManagerW(LPWSTR out, WORD room, WORD *length)
{
	WCHAR folder[MAX_PATH];
	clear_errors();
	GetSystemDirectoryW(folder, MAX_PATH);
	if (length)
		*length = (WORD)lstrlenW(folder);
	if (out && room)
		lstrcpynW(out, folder, room);
	if (out && lstrlenW(folder) >= room)
		return refuse(ODBC_ERROR_OUTPUT_STRING_TRUNCATED);
	return set_usage(L"ODBC Core", usage_of(L"ODBC Core") + 1) || refuse(ODBC_ERROR_USAGE_UPDATE_FAILED);
}
