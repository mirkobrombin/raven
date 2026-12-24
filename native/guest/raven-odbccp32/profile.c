/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbccp32 component: ODBC.INI and ODBCINST.INI, which are keys of the registry, and the files of single data sources. */
#include "installer.h"

UWORD config_mode = ODBC_BOTH_DSN;

BOOL WINAPI SQLGetConfigMode(UWORD *mode)
{
	clear_errors();
	*mode = config_mode;
	return TRUE;
}

BOOL WINAPI SQLSetConfigMode(UWORD mode)
{
	clear_errors();
	if (mode > ODBC_SYSTEM_DSN)
		return refuse(ODBC_ERROR_INVALID_PARAM_SEQUENCE);
	config_mode = mode;
	return TRUE;
}

int source_roots(HKEY out[2])
{
	int count = 0;
	if (config_mode != ODBC_SYSTEM_DSN)
		out[count++] = HKEY_CURRENT_USER;
	if (config_mode != ODBC_USER_DSN)
		out[count++] = HKEY_LOCAL_MACHINE;
	return count;
}

HKEY written_root(void) { return config_mode == ODBC_SYSTEM_DSN ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER; }

static BOOL path_of(const WCHAR *key, const WCHAR *section, WCHAR *out, int size)
{
	if (lstrlenW(key) + (section ? lstrlenW(section) : 0) + 2 > size)
		return FALSE;
	lstrcpyW(out, key);
	if (section) {
		lstrcatW(out, L"\\");
		lstrcatW(out, section);
	}
	return TRUE;
}

BOOL read_text(HKEY root, const WCHAR *key, const WCHAR *section, const WCHAR *name, WCHAR *out, DWORD size)
{
	WCHAR path[512];
	DWORD bytes = size * sizeof(WCHAR);
	return path_of(key, section, path, ARRAYSIZE(path)) && !RegGetValueW(root, path, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, out, &bytes);
}

BOOL write_text(HKEY root, const WCHAR *key, const WCHAR *section, const WCHAR *name, const WCHAR *text)
{
	WCHAR path[512];
	HKEY open;
	LSTATUS status;
	if (!path_of(key, section, path, ARRAYSIZE(path)))
		return FALSE;
	if (!text) {
		if (RegOpenKeyExW(root, path, 0, KEY_WRITE, &open))
			return TRUE;
		status = RegDeleteValueW(open, name);
		if (status == ERROR_FILE_NOT_FOUND)
			status = ERROR_SUCCESS;
	} else {
		if (RegCreateKeyExW(root, path, 0, NULL, 0, KEY_WRITE, NULL, &open, NULL))
			return FALSE;
		status = RegSetValueExW(open, name, 0, REG_SZ, (const BYTE *)text, (lstrlenW(text) + 1) * sizeof(WCHAR));
	}
	RegCloseKey(open);
	return !status;
}

BOOL delete_section(HKEY root, const WCHAR *key, const WCHAR *section)
{
	WCHAR path[512];
	LSTATUS status;
	if (!path_of(key, section, path, ARRAYSIZE(path)))
		return FALSE;
	status = RegDeleteTreeW(root, path);
	return !status || status == ERROR_FILE_NOT_FOUND;
}

/* Where the two names of files lead; any other is a file. */
static const WCHAR *key_of_file(const WCHAR *file)
{
	if (!file || !lstrcmpiW(file, L"ODBC.INI"))
		return SOURCES;
	return lstrcmpiW(file, L"ODBCINST.INI") ? NULL : DRIVERS;
}
