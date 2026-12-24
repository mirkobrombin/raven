/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbccp32 component: writing data sources down, and the setup library of the driver that knows what one needs. */
#include "installer.h"

#define LIST L"ODBC Data Sources"

BOOL WINAPI SQLValidDSNW(LPCWSTR source)
{
	static const WCHAR refused[] = L"[]{}(),;?*=!@\\";
	const WCHAR *at, *one;
	clear_errors();
	if (!source || !source[0] || lstrlenW(source) > SQL_MAX_DSN_LENGTH)
		return FALSE;
	for (at = source; *at; ++at)
		for (one = refused; *one; ++one)
			if (*at == *one)
				return FALSE;
	return TRUE;
}

BOOL WINAPI SQLWriteDSNToIniW(LPCWSTR source, LPCWSTR driver)
{
	const HKEY root = written_root();
	WCHAR path[MAX_PATH];
	if (!SQLValidDSNW(source))
		return refuse(ODBC_ERROR_INVALID_DSN);
	if (!driver || !driver[0])
		return refuse(ODBC_ERROR_INVALID_NAME);
	if (!read_text(HKEY_LOCAL_MACHINE, DRIVERS, driver, L"Driver", path, MAX_PATH))
		return refuse(ODBC_ERROR_COMPONENT_NOT_FOUND);
	/* A source that is written again begins anew. */
	delete_section(root, SOURCES, source);
	return (write_text(root, SOURCES, LIST, source, driver) && write_text(root, SOURCES, source, L"Driver", path)) || refuse(ODBC_ERROR_CREATE_DSN_FAILED);
}

BOOL WINAPI SQLRemoveDSNFromIniW(LPCWSTR source)
{
	HKEY roots[2];
	int count, index;
	if (!SQLValidDSNW(source))
		return refuse(ODBC_ERROR_INVALID_DSN);
	count = source_roots(roots);
	for (index = 0; index < count; ++index)
		if (!delete_section(roots[index], SOURCES, source) || !write_text(roots[index], SOURCES, LIST, source, NULL))
			return refuse(ODBC_ERROR_REMOVE_DSN_FAILED);
	return TRUE;
}

BOOL WINAPI SQLRemoveDefaultDataSource(void) { return SQLRemoveDSNFromIniW(L"Default"); }

/* ---- the setup library ---- */

typedef BOOL (WINAPI *config_wide)(HWND, WORD, LPCWSTR, LPCWSTR);
typedef BOOL (WINAPI *config_narrow)(HWND, WORD, LPCSTR, LPCSTR);
typedef BOOL (WINAPI *driver_wide)(HWND, WORD, LPCWSTR, LPCWSTR, LPWSTR, WORD, WORD *);
typedef BOOL (WINAPI *driver_narrow)(HWND, WORD, LPCSTR, LPCSTR, LPSTR, WORD, WORD *);

static HMODULE load_setup(const WCHAR *driver)
{
	WCHAR path[MAX_PATH], full[MAX_PATH];
	HMODULE library;
	if (!driver || !driver[0]) {
		refuse(ODBC_ERROR_INVALID_NAME);
		return NULL;
	}
	/* Small drivers are their own setup library. */
	if (!read_text(HKEY_LOCAL_MACHINE, DRIVERS, driver, L"Setup", path, MAX_PATH) && !read_text(HKEY_LOCAL_MACHINE, DRIVERS, driver, L"Driver", path, MAX_PATH)) {
		refuse(ODBC_ERROR_COMPONENT_NOT_FOUND);
		return NULL;
	}
	ExpandEnvironmentStringsW(path, full, MAX_PATH);
	if (!(library = LoadLibraryExW(full, NULL, LOAD_WITH_ALTERED_SEARCH_PATH)))
		refuse(ODBC_ERROR_LOAD_LIB_FAILED);
	return library;
}

/* A text, or a list when `list` says so, for a setup library that only knows bytes. */
static char *narrowed(const WCHAR *text, BOOL list)
{
	const WCHAR *at = text;
	char *out;
	int size;
	if (!text)
		return NULL;
	if (list)
		while (*at)
			at += lstrlenW(at) + 1;
	else
		at += lstrlenW(at);
	size = WideCharToMultiByte(CP_ACP, 0, text, (int)(at - text) + 1, NULL, 0, NULL, NULL);
	if ((out = take_memory(size + 1)))
		WideCharToMultiByte(CP_ACP, 0, text, (int)(at - text) + 1, out, size, NULL, NULL);
	return out;
}
