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
