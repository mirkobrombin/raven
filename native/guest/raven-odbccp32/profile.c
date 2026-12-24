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

/* The names in a key, each with a zero after it. */
static int list_names(HKEY root, const WCHAR *key, const WCHAR *section, WCHAR *out, int room)
{
	WCHAR path[512], name[256];
	DWORD index, size;
	HKEY open;
	int used = 0;
	if (!path_of(key, section, path, ARRAYSIZE(path)) || RegOpenKeyExW(root, path, 0, KEY_READ, &open))
		return 0;
	for (index = 0;; ++index) {
		size = ARRAYSIZE(name);
		if (section ? RegEnumValueW(open, index, name, &size, NULL, NULL, NULL, NULL) : RegEnumKeyExW(open, index, name, &size, NULL, NULL, NULL, NULL))
			break;
		if (used + (int)size + 2 > room)
			break;
		lstrcpyW(out + used, name);
		used += size + 1;
	}
	RegCloseKey(open);
	return used;
}

int WINAPI SQLGetPrivateProfileStringW(LPCWSTR section, LPCWSTR name, LPCWSTR other, LPWSTR out, int room, LPCWSTR file)
{
	const WCHAR *const key = key_of_file(file);
	HKEY roots[2] = {HKEY_LOCAL_MACHINE};
	int count = 1, index;
	clear_errors();
	if (!out || room <= 0) {
		refuse(ODBC_ERROR_INVALID_BUFF_LEN);
		return 0;
	}
	out[0] = 0;
	if (!key)
		return GetPrivateProfileStringW(section, name, other, out, room, file);
	if (key[lstrlenW(L"Software\\ODBC\\ODBC")] == '.')
		count = source_roots(roots);
	if (!section || !name) {
		int used = 0;
		for (index = 0; index < count; ++index)
			used += list_names(roots[index], key, section, out + used, room - used);
		out[used] = 0;
		return used;
	}
	for (index = 0; index < count; ++index) {
		WCHAR *const text = take_memory(32768 * sizeof(WCHAR));
		if (text && read_text(roots[index], key, section, name, text, 32768)) {
			lstrcpynW(out, text, room);
			free_memory(text);
			return lstrlenW(out);
		}
		free_memory(text);
	}
	lstrcpynW(out, other ? other : L"", room);
	return lstrlenW(out);
}

int WINAPI SQLGetPrivateProfileString(LPCSTR section, LPCSTR name, LPCSTR other, LPSTR out, int room, LPCSTR file)
{
	WCHAR *const wide_section = widen(section), *const wide_name = widen(name), *const wide_other = widen(other), *const wide_file = widen(file);
	WCHAR *const text = room > 0 ? take_memory((room + 1) * sizeof(WCHAR)) : NULL;
	int size = 0;
	if (text && out) {
		WORD length;
		size = SQLGetPrivateProfileStringW(wide_section, wide_name, wide_other, text, room, wide_file);
		/* A list keeps the zeros between its names, and the one that ends it. */
		narrow_into(text, section && name ? size : size + 1, out, room, &length);
		size = section && name ? min((int)length, room - 1) : max(min((int)length, room) - 1, 0);
	}
	free_memory(text);
	free_memory(wide_section);
	free_memory(wide_name);
	free_memory(wide_other);
	free_memory(wide_file);
	return size;
}

BOOL WINAPI SQLWritePrivateProfileStringW(LPCWSTR section, LPCWSTR name, LPCWSTR text, LPCWSTR file)
{
	const WCHAR *const key = key_of_file(file);
	HKEY root;
	clear_errors();
	if (!section || !section[0])
		return refuse(ODBC_ERROR_INVALID_STR);
	if (!key)
		return WritePrivateProfileStringW(section, name, text, file) || refuse(ODBC_ERROR_REQUEST_FAILED);
	root = key[lstrlenW(L"Software\\ODBC\\ODBC")] == '.' ? written_root() : HKEY_LOCAL_MACHINE;
	return (name ? write_text(root, key, section, name, text) : delete_section(root, key, section)) || refuse(ODBC_ERROR_REQUEST_FAILED);
}

BOOL WINAPI SQLWritePrivateProfileString(LPCSTR section, LPCSTR name, LPCSTR text, LPCSTR file)
{
	WCHAR *const wide_section = widen(section), *const wide_name = widen(name), *const wide_text = widen(text), *const wide_file = widen(file);
	const BOOL done = SQLWritePrivateProfileStringW(wide_section, wide_name, wide_text, wide_file);
	free_memory(wide_section);
	free_memory(wide_name);
	free_memory(wide_text);
	free_memory(wide_file);
	return done;
}

/* ---- data sources in files ---- */

static BOOL file_path(const WCHAR *file, WCHAR *out)
{
	out[0] = 0;
	if (!file || !file[0])
		return FALSE;
	if (file[0] != '\\' && file[1] != ':') {
		if (!read_text(HKEY_LOCAL_MACHINE, SOURCES, L"ODBC File DSN", L"DefaultDSNDir", out, MAX_PATH) || !out[0]) {
			GetEnvironmentVariableW(L"CommonProgramFiles", out, MAX_PATH - 32);
			lstrcatW(out, L"\\ODBC");
			CreateDirectoryW(out, NULL);
			lstrcatW(out, L"\\Data Sources");
			CreateDirectoryW(out, NULL);
		}
		lstrcatW(out, L"\\");
	}
	if (lstrlenW(out) + lstrlenW(file) + 5 > MAX_PATH)
		return FALSE;
	lstrcatW(out, file);
	if (lstrlenW(out) < 4 || lstrcmpiW(out + lstrlenW(out) - 4, L".dsn"))
		lstrcatW(out, L".dsn");
	return TRUE;
}

BOOL WINAPI SQLReadFileDSNW(LPCWSTR file, LPCWSTR section, LPCWSTR name, LPWSTR out, WORD room, WORD *length)
{
	WCHAR path[MAX_PATH], text[2048];
	DWORD size;
	clear_errors();
	if (!out || !room)
		return refuse(ODBC_ERROR_INVALID_BUFF_LEN);
	if (!file_path(file, path) || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
		return refuse(ODBC_ERROR_INVALID_PATH);
	if (!section && name)
		return refuse(ODBC_ERROR_REQUEST_FAILED);
	size = section && !name ? GetPrivateProfileSectionW(section, text, ARRAYSIZE(text), path) :
		GetPrivateProfileStringW(section, name, L"", text, ARRAYSIZE(text), path);
	/* The parts of a list are parted by semicolons here. */
	if (!section || !name) {
		DWORD index;
		for (index = 0; index < size; ++index)
			if (!text[index])
				text[index] = ';';
		text[size] = 0;
	}
	if (length)
		*length = (WORD)size;
	if (section && name && !size)
		return refuse(ODBC_ERROR_REQUEST_FAILED);
	lstrcpynW(out, text, room);
	return size < room || refuse(ODBC_ERROR_OUTPUT_STRING_TRUNCATED);
}

BOOL WINAPI SQLReadFileDSN(LPCSTR file, LPCSTR section, LPCSTR name, LPSTR out, WORD room, WORD *length)
{
	WCHAR *const wide_file = widen(file), *const wide_section = widen(section), *const wide_name = widen(name), text[2048];
	WORD size = 0;
	BOOL done = SQLReadFileDSNW(wide_file, wide_section, wide_name, text, ARRAYSIZE(text), &size);
	if (done && !narrow_into(text, size, out, room, length))
		done = refuse(ODBC_ERROR_OUTPUT_STRING_TRUNCATED);
	free_memory(wide_file);
	free_memory(wide_section);
	free_memory(wide_name);
	return done;
}

BOOL WINAPI SQLWriteFileDSNW(LPCWSTR file, LPCWSTR section, LPCWSTR name, LPCWSTR text)
{
	WCHAR path[MAX_PATH];
	clear_errors();
	if (!file_path(file, path))
		return refuse(ODBC_ERROR_INVALID_PATH);
	return WritePrivateProfileStringW(section, name, text, path) || refuse(ODBC_ERROR_REQUEST_FAILED);
}

BOOL WINAPI SQLWriteFileDSN(LPCSTR file, LPCSTR section, LPCSTR name, LPCSTR text)
{
	WCHAR *const wide_file = widen(file), *const wide_section = widen(section), *const wide_name = widen(name), *const wide_text = widen(text);
	const BOOL done = SQLWriteFileDSNW(wide_file, wide_section, wide_name, wide_text);
	free_memory(wide_file);
	free_memory(wide_section);
	free_memory(wide_name);
	free_memory(wide_text);
	return done;
}
