/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"

/* The library's version and the functions around symbol servers, source servers and debug files that no current compiler makes. */

API(LPAPI_VERSION) ImagehlpApiVersionEx(LPAPI_VERSION version)
{
	if (version)
		*version = (API_VERSION){4, 0, 2, 0};
	return version;
}

API(LPAPI_VERSION) ImagehlpApiVersion(void)
{
	static API_VERSION version;
	return ImagehlpApiVersionEx(&version);
}

static DWORD load_error;

API(DWORD) GetSymLoadError(void) { return load_error; }
API(void) SetSymLoadError(DWORD error) { load_error = error; }
API(void) SetCheckUserInterruptShared(LPVOID function) {}
API(void) RemoveInvalidModuleList(HANDLE process) {}
API(void) ReportSymbolLoadSummary(HANDLE process, PCWSTR name, PVOID data) {}

API(PIMAGE_DEBUG_INFORMATION) MapDebugInformation(HANDLE file, PSTR name, PSTR path, DWORD base)
{
	SetLastError(ERROR_NOT_SUPPORTED);
	return NULL;
}

API(BOOL) UnmapDebugInformation(PIMAGE_DEBUG_INFORMATION information) { return set_error(ERROR_INVALID_PARAMETER); }

/* The search path of a process's symbols, for the forms that take the process instead of a path. */
static WCHAR *own_path(HANDLE process)
{
	WCHAR path[2048];
	if (!SymGetSearchPathW(process, path, ARRAYSIZE(path)))
		return NULL;
	const SIZE_T size = ((SIZE_T)lstrlenW(path) + 1) * 2;
	WCHAR *copy = grab(size);
	if (copy)
		memcpy(copy, path, size);
	return copy;
}

API(HANDLE) SymFindDebugInfoFileW(HANDLE process, PCWSTR name, PWSTR found, PFIND_DEBUG_FILE_CALLBACKW callback, PVOID context)
{
	WCHAR *path = own_path(process);
	const HANDLE file = path ? FindDebugInfoFileExW(name, path, found, callback, context) : NULL;
	release(path);
	return file;
}

API(HANDLE) SymFindExecutableImageW(HANDLE process, PCWSTR name, PWSTR found, PFIND_EXE_FILE_CALLBACKW callback, PVOID context)
{
	WCHAR *path = own_path(process);
	const HANDLE file = path ? FindExecutableImageExW(name, path, found, callback, context) : NULL;
	release(path);
	return file;
}

API(HANDLE) SymFindDebugInfoFile(HANDLE process, PCSTR name, PSTR found, PFIND_DEBUG_FILE_CALLBACK callback, PVOID context)
{
	char path[2048];
	return SymGetSearchPath(process, path, sizeof path) ? FindDebugInfoFileEx(name, path, found, callback, context) : NULL;
}

API(HANDLE) SymFindExecutableImage(HANDLE process, PCSTR name, PSTR found, PFIND_EXE_FILE_CALLBACK callback, PVOID context)
{
	char path[2048];
	return SymGetSearchPath(process, path, sizeof path) ? FindExecutableImageEx(name, path, found, callback, context) : NULL;
}
