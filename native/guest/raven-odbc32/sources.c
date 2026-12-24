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

static SQLRETURN next_source(SQLHENV given, SQLUSMALLINT direction, void *name, SQLSMALLINT room, SQLSMALLINT *length, void *about, SQLSMALLINT about_room,
	SQLSMALLINT *about_length, BOOL wide)
{
	environment *const self = enter(given, SQL_HANDLE_ENV);
	WCHAR source[MAX_PATH], text[MAX_PATH];
	if (!self)
		return SQL_INVALID_HANDLE;
	if (!self->version)
		return fail(&self->base, SEQUENCE);
	if (room < 0 || about_room < 0)
		return fail(&self->base, BAD_LENGTH);
	switch (direction) {
	case SQL_FETCH_FIRST: self->source = 0, self->sources = 0, self->kind = 0; break;
	case SQL_FETCH_FIRST_USER: self->source = 0, self->sources = 0, self->kind = SQL_FETCH_FIRST_USER; break;
	case SQL_FETCH_FIRST_SYSTEM: self->source = 0, self->sources = 1, self->kind = SQL_FETCH_FIRST_SYSTEM; break;
	case SQL_FETCH_NEXT: break;
	default: return fail(&self->base, BAD_DIRECTION);
	}
	while (!read_list(self->sources, self->source, source, ARRAYSIZE(source), text, ARRAYSIZE(text))) {
		if (self->sources || self->kind == SQL_FETCH_FIRST_USER) {
			/* The next call begins again. */
			self->source = 0;
			self->sources = self->kind == SQL_FETCH_FIRST_SYSTEM;
			return leave(&self->base, SQL_NO_DATA);
		}
		self->sources = 1;
		self->source = 0;
	}
	++self->source;
	return give_two(self, source, name, room, length, text, about, about_room, about_length, wide);
}

SQLRETURN SQL_API SQLDataSources(SQLHENV given, SQLUSMALLINT direction, SQLCHAR *name, SQLSMALLINT room, SQLSMALLINT *length, SQLCHAR *about,
	SQLSMALLINT about_room, SQLSMALLINT *about_length)
{
	return next_source(given, direction, name, room, length, about, about_room, about_length, FALSE);
}

SQLRETURN SQL_API SQLDataSourcesW(SQLHENV given, SQLUSMALLINT direction, SQLWCHAR *name, SQLSMALLINT room, SQLSMALLINT *length, SQLWCHAR *about,
	SQLSMALLINT about_room, SQLSMALLINT *about_length)
{
	return next_source(given, direction, name, room, length, about, about_room, about_length, TRUE);
}

/* What the registry says of a driver as "name=value", each with a zero after it; returns the characters without the last zero. */
static int describe_driver(const WCHAR *driver, WCHAR *out, int size)
{
	WCHAR path[512];
	HKEY open;
	DWORD index;
	int used = 0;
	out[0] = 0;
	lstrcpyW(path, DRIVERS);
	lstrcpynW(path + lstrlenW(path), driver, ARRAYSIZE(path) - lstrlenW(path));
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &open))
		return 0;
	for (index = 0;; ++index) {
		WCHAR name[80], value[MAX_PATH] = L"";
		DWORD name_size = ARRAYSIZE(name), bytes = sizeof value - sizeof(WCHAR), type, number;
		if (RegEnumValueW(open, index, name, &name_size, NULL, &type, (BYTE *)value, &bytes))
			break;
		if (type == REG_DWORD) {
			memcpy(&number, value, sizeof number);
			wsprintfW(value, L"%u", number);
		}
		if (used + (int)name_size + lstrlenW(value) + 3 > size)
			break;
		lstrcpyW(out + used, name);
		lstrcatW(out + used, L"=");
		lstrcatW(out + used, value);
		used += lstrlenW(out + used) + 1;
	}
	RegCloseKey(open);
	out[used] = 0;
	return used;
}

static SQLRETURN next_driver(SQLHENV given, SQLUSMALLINT direction, void *name, SQLSMALLINT room, SQLSMALLINT *length, void *about, SQLSMALLINT about_room,
	SQLSMALLINT *about_length, BOOL wide)
{
	environment *const self = enter(given, SQL_HANDLE_ENV);
	WCHAR driver[MAX_PATH], text[2048];
	const WCHAR *from;
	BOOL whole, one_whole;
	SQLINTEGER size;
	char *bytes = about;
	int used = 0, unit = wide ? sizeof(WCHAR) : 1;
	if (!self)
		return SQL_INVALID_HANDLE;
	if (!self->version)
		return fail(&self->base, SEQUENCE);
	if (room < 0 || about_room < 0)
		return fail(&self->base, BAD_LENGTH);
	if (direction == SQL_FETCH_FIRST)
		self->source = 0;
	else if (direction != SQL_FETCH_NEXT)
		return fail(&self->base, BAD_DIRECTION);
	if (!read_list(2, self->source, driver, ARRAYSIZE(driver), text, ARRAYSIZE(text))) {
		self->source = 0;
		return leave(&self->base, SQL_NO_DATA);
	}
	++self->source;
	size = put_text(driver, name, room, wide, &whole);
	if (length)
		*length = (SQLSMALLINT)size;
	describe_driver(driver, text, ARRAYSIZE(text));
	/* One text after the other, with a zero more after the last. */
	for (from = text; *from; from += lstrlenW(from) + 1) {
		const int left = about_room - used - 1;
		used += put_text(from, about && left > 0 ? bytes + used * unit : NULL, left, wide, &one_whole) + 1;
		whole = whole && one_whole && (!about || left > 0);
	}
	if (about && about_room > 0)
		ZeroMemory(bytes + min(used, about_room - 1) * unit, unit);
	if (about_length)
		*about_length = (SQLSMALLINT)used;
	return whole ? leave(&self->base, SQL_SUCCESS) : warn(&self->base, CUT_TEXT);
}

SQLRETURN SQL_API SQLDrivers(SQLHENV given, SQLUSMALLINT direction, SQLCHAR *name, SQLSMALLINT room, SQLSMALLINT *length, SQLCHAR *about,
	SQLSMALLINT about_room, SQLSMALLINT *about_length)
{
	return next_driver(given, direction, name, room, length, about, about_room, about_length, FALSE);
}

SQLRETURN SQL_API SQLDriversW(SQLHENV given, SQLUSMALLINT direction, SQLWCHAR *name, SQLSMALLINT room, SQLSMALLINT *length, SQLWCHAR *about,
	SQLSMALLINT about_room, SQLSMALLINT *about_length)
{
	return next_driver(given, direction, name, room, length, about, about_room, about_length, TRUE);
}
