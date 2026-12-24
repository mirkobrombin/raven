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

BOOL WINAPI SQLConfigDataSourceW(HWND owner, WORD request, LPCWSTR driver, LPCWSTR attributes)
{
	const UWORD mode = config_mode;
	HMODULE library;
	config_wide wide;
	config_narrow narrow;
	BOOL done;
	clear_errors();
	if (request == ODBC_REMOVE_DEFAULT_DSN)
		return SQLRemoveDefaultDataSource();
	if (!request || request > ODBC_REMOVE_DEFAULT_DSN)
		return refuse(ODBC_ERROR_INVALID_REQUEST_TYPE);
	if (!(library = load_setup(driver)))
		return FALSE;
	/* The requests for sources of the system are the same three for the library, which writes where the mode says. */
	config_mode = request >= ODBC_ADD_SYS_DSN ? ODBC_SYSTEM_DSN : ODBC_USER_DSN;
	if (request >= ODBC_ADD_SYS_DSN)
		request -= ODBC_ADD_SYS_DSN - ODBC_ADD_DSN;
	wide = (config_wide)(void *)GetProcAddress(library, "ConfigDSNW");
	narrow = (config_narrow)(void *)GetProcAddress(library, "ConfigDSN");
	if (wide) {
		done = wide(owner, request, driver, attributes);
	} else if (narrow) {
		char *const name = narrowed(driver, FALSE), *const list = narrowed(attributes, TRUE);
		done = narrow(owner, request, name, list);
		free_memory(name);
		free_memory(list);
	} else {
		done = refuse(ODBC_ERROR_LOAD_LIB_FAILED);
	}
	config_mode = mode;
	FreeLibrary(library);
	if (!done && SQLInstallerErrorW(1, NULL, NULL, 0, NULL) == SQL_NO_DATA)
		refuse(ODBC_ERROR_REQUEST_FAILED);
	return done;
}

BOOL WINAPI SQLConfigDriverW(HWND owner, WORD request, LPCWSTR driver, LPCWSTR arguments, LPWSTR out, WORD room, WORD *length)
{
	HMODULE library;
	driver_wide wide;
	driver_narrow narrow;
	WORD size = 0;
	BOOL done = TRUE;
	clear_errors();
	if (!request)
		return refuse(ODBC_ERROR_INVALID_REQUEST_TYPE);
	if (!(library = load_setup(driver)))
		return FALSE;
	if (out && room)
		out[0] = 0;
	wide = (driver_wide)(void *)GetProcAddress(library, "ConfigDriverW");
	narrow = (driver_narrow)(void *)GetProcAddress(library, "ConfigDriver");
	if (wide) {
		done = wide(owner, request, driver, arguments, out, room, &size);
	} else if (narrow) {
		char *const name = narrowed(driver, FALSE), *const list = narrowed(arguments, FALSE), said[1024] = "";
		done = narrow(owner, request, name, list, said, sizeof said, &size);
		if (out && room)
			MultiByteToWideChar(CP_ACP, 0, said, -1, out, room);
		free_memory(name);
		free_memory(list);
	}
	if (length)
		*length = size;
	FreeLibrary(library);
	if (!done && SQLInstallerErrorW(1, NULL, NULL, 0, NULL) == SQL_NO_DATA)
		refuse(ODBC_ERROR_REQUEST_FAILED);
	return done;
}

BOOL WINAPI SQLCreateDataSourceW(HWND owner, LPCWSTR source)
{
	WCHAR driver[256], attributes[SQL_MAX_DSN_LENGTH + 8] = {0};
	clear_errors();
	if (!IsWindow(owner))
		return refuse(ODBC_ERROR_INVALID_HWND);
	if (source && source[0]) {
		if (!SQLValidDSNW(source))
			return refuse(ODBC_ERROR_INVALID_DSN);
		lstrcpyW(attributes, L"DSN=");
		lstrcatW(attributes, source);
	}
	if (!choose_driver(owner, driver, ARRAYSIZE(driver)))
		return refuse(ODBC_ERROR_USER_CANCELED);
	return SQLConfigDataSourceW(owner, config_mode == ODBC_SYSTEM_DSN ? ODBC_ADD_SYS_DSN : ODBC_ADD_DSN, driver, attributes);
}

/* ---- the same in ANSI ---- */

BOOL WINAPI SQLValidDSN(LPCSTR source)
{
	WCHAR *const wide = widen(source);
	const BOOL done = SQLValidDSNW(wide);
	free_memory(wide);
	return done;
}

BOOL WINAPI SQLWriteDSNToIni(LPCSTR source, LPCSTR driver)
{
	WCHAR *const wide = widen(source), *const wide_driver = widen(driver);
	const BOOL done = SQLWriteDSNToIniW(wide, wide_driver);
	free_memory(wide);
	free_memory(wide_driver);
	return done;
}

BOOL WINAPI SQLRemoveDSNFromIni(LPCSTR source)
{
	WCHAR *const wide = widen(source);
	const BOOL done = SQLRemoveDSNFromIniW(wide);
	free_memory(wide);
	return done;
}

BOOL WINAPI SQLCreateDataSource(HWND owner, LPCSTR source)
{
	WCHAR *const wide = widen(source);
	const BOOL done = SQLCreateDataSourceW(owner, wide);
	free_memory(wide);
	return done;
}

BOOL WINAPI SQLConfigDataSource(HWND owner, WORD request, LPCSTR driver, LPCSTR attributes)
{
	WCHAR *const wide = widen(driver), *const list = widen_list(attributes);
	const BOOL done = SQLConfigDataSourceW(owner, request, wide, list);
	free_memory(wide);
	free_memory(list);
	return done;
}

BOOL WINAPI SQLConfigDriver(HWND owner, WORD request, LPCSTR driver, LPCSTR arguments, LPSTR out, WORD room, WORD *length)
{
	WCHAR *const wide = widen(driver), *const list = widen(arguments), said[1024] = L"";
	BOOL done = SQLConfigDriverW(owner, request, wide, list, said, ARRAYSIZE(said), NULL);
	if (done && !narrow_into(said, lstrlenW(said), out, room, length))
		done = refuse(ODBC_ERROR_OUTPUT_STRING_TRUNCATED);
	free_memory(wide);
	free_memory(list);
	return done;
}
