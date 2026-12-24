/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven odbc32 component: the data sources and the drivers that the registry names. */
#include "manager.h"

#define SOURCES L"Software\\ODBC\\ODBC.INI\\"
#define DRIVERS L"Software\\ODBC\\ODBCINST.INI\\"

static BOOL read_value(HKEY root, const WCHAR *key, const WCHAR *name, const WCHAR *value, WCHAR *out, DWORD size)
{
	WCHAR path[512], raw[MAX_PATH];
	DWORD bytes = sizeof raw;
	HKEY open;
	LSTATUS status;
	if (lstrlenW(key) + lstrlenW(name) >= (int)ARRAYSIZE(path))
		return FALSE;
	lstrcpyW(path, key);
	lstrcatW(path, name);
	if (RegOpenKeyExW(root, path, 0, KEY_READ, &open))
		return FALSE;
	/* Drivers of the system are often given with %SystemRoot%, in a plain text too. */
	status = RegGetValueW(open, NULL, value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, raw, &bytes);
	RegCloseKey(open);
	if (status || !raw[0])
		return FALSE;
	bytes = ExpandEnvironmentStringsW(raw, out, size);
	return bytes && bytes <= size;
}

BOOL driver_by_name(const WCHAR *name, WCHAR *path, DWORD size)
{
	return read_value(HKEY_LOCAL_MACHINE, DRIVERS, name, L"Driver", path, size) || read_value(HKEY_CURRENT_USER, DRIVERS, name, L"Driver", path, size);
}

BOOL driver_of_source(const WCHAR *source, WCHAR *path, DWORD size)
{
	static HKEY const roots[] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
	WCHAR name[MAX_PATH];
	int index;
	for (index = 0; index < 2; ++index) {
		if (read_value(roots[index], SOURCES, source, L"Driver", path, size))
			return TRUE;
		/* The list of the sources tells the name of the driver as well. */
		if (read_value(roots[index], SOURCES, L"ODBC Data Sources", source, name, ARRAYSIZE(name)) && driver_by_name(name, path, size))
			return TRUE;
	}
	return FALSE;
}

static HKEY open_list(int which)
{
	HKEY open = NULL;
	if (which < 2)
		RegOpenKeyExW(which ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, SOURCES L"ODBC Data Sources", 0, KEY_READ, &open);
	else
		RegOpenKeyExW(HKEY_LOCAL_MACHINE, DRIVERS L"ODBC Drivers", 0, KEY_READ, &open);
	return open;
}

/* The values of a list one after the other: their names, and what is written there. */
static BOOL read_list(int which, int index, WCHAR *name, DWORD name_size, WCHAR *value, DWORD value_size)
{
	const HKEY open = open_list(which);
	DWORD bytes = (value_size - 1) * sizeof(WCHAR), type;
	LSTATUS status;
	if (!open)
		return FALSE;
	ZeroMemory(value, value_size * sizeof(WCHAR));
	status = RegEnumValueW(open, index, name, &name_size, NULL, &type, (BYTE *)value, &bytes);
	RegCloseKey(open);
	return !status;
}

static SQLRETURN give_two(environment *self, const WCHAR *first, void *out, SQLSMALLINT room, SQLSMALLINT *length, const WCHAR *second, void *more,
	SQLSMALLINT more_room, SQLSMALLINT *more_length, BOOL wide)
{
	BOOL whole, more_whole;
	const SQLINTEGER size = put_text(first, out, room, wide, &whole), more_size = put_text(second, more, more_room, wide, &more_whole);
	if (length)
		*length = (SQLSMALLINT)size;
	if (more_length)
		*more_length = (SQLSMALLINT)more_size;
	return whole && more_whole ? leave(&self->base, SQL_SUCCESS) : warn(&self->base, CUT_TEXT);
}
