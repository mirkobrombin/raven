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
