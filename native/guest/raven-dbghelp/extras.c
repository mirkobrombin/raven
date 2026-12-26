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

/* The file of symbols of an image: 1 the image itself, 2 a debug file, 3 the program database. */
API(BOOL) SymGetSymbolFileW(HANDLE process, PCWSTR path, PCWSTR name, DWORD type, PWSTR symbols, size_t symbols_size, PWSTR debug, size_t debug_size)
{
	enum { DATABASE = 3 };
	SYMSRV_INDEX_INFOW about = {.sizeofstruct = sizeof about};
	WCHAR *own = path ? NULL : own_path(process), folder[2048], found[MAX_PATH] = L"";
	if (type != DATABASE || !SymSrvGetFileIndexInfoW(name, &about, 0) || !about.pdbfile[0]) {
		release(own);
		return set_error(ERROR_FILE_NOT_FOUND);
	}
	/* The folder of the image counts first. */
	copy_wide(folder, MAX_PATH, name);
	((WCHAR *)file_part(folder))[0] = 0;
	lstrcatW(folder, L";");
	if ((path || own) && lstrlenW(path ? path : own) + lstrlenW(folder) < (int)ARRAYSIZE(folder))
		lstrcatW(folder, path ? path : own);
	release(own);
	const HANDLE file = FindDebugInfoFileExW(about.pdbfile, folder, found, NULL, NULL);
	if (!file)
		return FALSE;
	CloseHandle(file);
	if (symbols && symbols_size)
		copy_wide(symbols, symbols_size, about.pdbfile);
	if (debug && debug_size)
		copy_wide(debug, debug_size, found);
	return TRUE;
}

API(BOOL) SymGetSymbolFile(HANDLE process, PCSTR path, PCSTR name, DWORD type, PSTR symbols, size_t symbols_size, PSTR debug, size_t debug_size)
{
	WCHAR *wide_path = path ? wide_copy(path) : NULL, wide_name[MAX_PATH], wide_symbols[MAX_PATH], wide_debug[MAX_PATH];
	to_wide(wide_name, MAX_PATH, name);
	const BOOL done = SymGetSymbolFileW(process, wide_path, wide_name, type, wide_symbols, MAX_PATH, wide_debug, MAX_PATH);
	release(wide_path);
	if (done && symbols && symbols_size)
		to_ansi(symbols, (int)symbols_size, wide_symbols);
	if (done && debug && debug_size)
		to_ansi(debug, (int)debug_size, wide_debug);
	return done;
}

/* Where a file stands in a store: its identity and age, or its date and size. */
API(BOOL) SymSrvGetFileIndexStringW(HANDLE process, PCWSTR store, PCWSTR path, PWSTR index, size_t size, DWORD flags)
{
	SYMSRV_INDEX_INFOW about = {.sizeofstruct = sizeof about};
	WCHAR text[MAX_PATH + 48];
	if (!SymSrvGetFileIndexInfoW(path, &about, 0))
		return FALSE;
	if (about.timestamp)
		wsprintfW(text, L"%.200s\\%08X%x\\", about.file, about.timestamp, about.size);
	else
		wsprintfW(text, L"%.200s\\%08X%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X%x\\", about.file, about.guid.Data1, about.guid.Data2, about.guid.Data3,
			about.guid.Data4[0], about.guid.Data4[1], about.guid.Data4[2], about.guid.Data4[3], about.guid.Data4[4], about.guid.Data4[5], about.guid.Data4[6],
			about.guid.Data4[7], about.age);
	if ((size_t)lstrlenW(text) >= size)
		return set_error(ERROR_INSUFFICIENT_BUFFER);
	copy_wide(index, size, text);
	return TRUE;
}

API(BOOL) SymSrvGetFileIndexString(HANDLE process, PCSTR store, PCSTR path, PSTR index, size_t size, DWORD flags)
{
	WCHAR wide[MAX_PATH], text[MAX_PATH + 48];
	to_wide(wide, MAX_PATH, path);
	if (!SymSrvGetFileIndexStringW(process, NULL, wide, text, ARRAYSIZE(text), flags))
		return FALSE;
	if ((size_t)lstrlenW(text) >= size)
		return set_error(ERROR_INSUFFICIENT_BUFFER);
	to_ansi(index, (int)size, text);
	return TRUE;
}

/* Files are found in stores but not put into them. */
static void *not_supported(void)
{
	SetLastError(ERROR_NOT_SUPPORTED);
	return NULL;
}

API(PCSTR) SymSrvStoreFile(HANDLE process, PCSTR store, PCSTR file, DWORD flags) { return not_supported(); }
API(PCWSTR) SymSrvStoreFileW(HANDLE process, PCWSTR store, PCWSTR file, DWORD flags) { return not_supported(); }
API(PCSTR) SymSrvStoreSupplement(HANDLE process, const PCTSTR path, PCSTR node, PCSTR file, DWORD flags) { return not_supported(); }
API(PCWSTR) SymSrvStoreSupplementW(HANDLE process, PCWSTR path, PCWSTR node, PCWSTR file, DWORD flags) { return not_supported(); }
API(PCSTR) SymSrvGetSupplement(HANDLE process, PCSTR path, PCSTR node, PCSTR file) { return not_supported(); }
API(PCWSTR) SymSrvGetSupplementW(HANDLE process, PCWSTR path, PCWSTR node, PCWSTR file) { return not_supported(); }
API(PCSTR) SymSrvDeltaName(HANDLE process, PCSTR path, PCSTR type, PCSTR first, PCSTR second) { return not_supported(); }
API(PCWSTR) SymSrvDeltaNameW(HANDLE process, PCWSTR path, PCWSTR type, PCWSTR first, PCWSTR second) { return not_supported(); }
API(BOOL) SymAddSourceStream(HANDLE process, ULONG64 base, PCSTR name, PBYTE bytes, size_t size) { return set_error(ERROR_NOT_SUPPORTED); }
API(BOOL) SymAddSourceStreamA(HANDLE process, ULONG64 base, PCSTR name, PBYTE bytes, size_t size) { return set_error(ERROR_NOT_SUPPORTED); }
API(BOOL) SymAddSourceStreamW(HANDLE process, ULONG64 base, PCWSTR name, PBYTE bytes, size_t size) { return set_error(ERROR_NOT_SUPPORTED); }
API(BOOL) SymGetSourceFileFromToken(HANDLE process, PVOID token, PCSTR parameters, PSTR path, DWORD size) { return set_error(ERROR_INVALID_PARAMETER); }
API(BOOL) SymGetSourceFileFromTokenW(HANDLE process, PVOID token, PCWSTR parameters, PWSTR path, DWORD size) { return set_error(ERROR_INVALID_PARAMETER); }
API(BOOL) SymGetSourceVarFromToken(HANDLE process, PVOID token, PCSTR parameters, PCSTR name, PSTR value, DWORD size) { return set_error(ERROR_INVALID_PARAMETER); }
API(BOOL) SymGetSourceVarFromTokenW(HANDLE process, PVOID token, PCWSTR parameters, PCWSTR name, PWSTR value, DWORD size) { return set_error(ERROR_INVALID_PARAMETER); }
API(BOOL) SymEnumSourceFileTokens(HANDLE process, ULONG64 base, PVOID callback) { return set_error(ERROR_NOT_SUPPORTED); }

/* No program database here says that the linker moved its code around. */
API(BOOL) SymGetOmaps(HANDLE process, DWORD64 base, PVOID *to, PDWORD64 to_count, PVOID *from, PDWORD64 from_count) { return set_error(ERROR_NOT_FOUND); }
API(BOOL) SymGetScope(HANDLE process, ULONG64 base, DWORD index, PSYMBOL_INFO out) { return set_error(ERROR_NOT_FOUND); }
API(BOOL) SymGetScopeW(HANDLE process, ULONG64 base, DWORD index, PSYMBOL_INFOW out) { return set_error(ERROR_NOT_FOUND); }
API(BOOL) SymGetTypeInfoEx(HANDLE process, DWORD64 base, PVOID parameters) { return set_error(ERROR_NOT_SUPPORTED); }
API(DWORD) SymCompareInlineTrace(HANDLE process, DWORD64 first, DWORD first_context, DWORD64 first_return, DWORD64 second, DWORD64 second_return) { return 0; }

typedef struct offsets {
	PDWORD64 out;
	ULONG room, highest;
	const char *file;
} offsets;

static BOOL CALLBACK take_offset(PSRCCODEINFO line, PVOID context)
{
	offsets *to = context;
	if (line->LineNumber && line->LineNumber <= to->room && !to->out[line->LineNumber - 1])
		to->out[line->LineNumber - 1] = line->Address;
	if (line->LineNumber > to->highest)
		to->highest = line->LineNumber;
	return TRUE;
}

/* The address of each line of a file; the answer is the highest line. */
API(ULONG) SymGetFileLineOffsets64(HANDLE process, PCSTR module_name, PCSTR file, PDWORD64 buffer, ULONG lines)
{
	offsets to = {buffer, lines, 0, file};
	DWORD64 base = 0;
	lock_symbols();
	session *of = session_of(process);
	const module *one = of && module_name ? module_named(of, module_name, length_of(module_name)) : of ? of->modules : NULL;
	base = one ? one->base : 0;
	unlock_symbols();
	memset(buffer, 0, lines * sizeof *buffer);
	if (!base || !SymEnumLines(process, base, NULL, file, take_offset, &to))
		return (ULONG)-1;
	return to.highest;
}

/* The processes that have a symbol handler here: only what asks. */
API(BOOL) SymEnumProcesses(BOOL(CALLBACK *callback)(HANDLE, PVOID), PVOID context)
{
	const HANDLE process = GetCurrentProcess();
	lock_symbols();
	const BOOL known = session_of(process) != NULL;
	unlock_symbols();
	if (known)
		callback(process, context);
	return TRUE;
}

/* Pieces of memory and where their contents are, as readers of dumps gather them. */
typedef struct piece {
	DWORD64 start, size;
	const BYTE *bytes;
} piece;

API(PVOID) RangeMapCreate(void) { return grab(sizeof(table)); }

API(void) RangeMapFree(PVOID map)
{
	if (map)
		release(((table *)map)->items);
	release(map);
}

API(BOOL) RangeMapRemove(PVOID map, DWORD64 tag) { return set_error(ERROR_NOT_FOUND); }

API(BOOL) RangeMapAddPeImageSections(PVOID map, PCWSTR name, PVOID mapping, DWORD size, DWORD64 base, DWORD64 tag, DWORD flags)
{
	image from = {.view = mapping, .view_size = size};
	if (!map || !mapping || !image_open(&from))
		return set_error(ERROR_INVALID_PARAMETER);
	const IMAGE_SECTION_HEADER *section = (const IMAGE_SECTION_HEADER *)(from.view + from.sections);
	for (WORD i = 0; i < from.section_count; ++i, ++section) {
		piece *made = section->PointerToRawData < size ? append(map, sizeof *made) : NULL;
		if (made)
			*made = (piece){(base ? base : from.preferred) + section->VirtualAddress, section->SizeOfRawData < size - section->PointerToRawData ? section->SizeOfRawData :
				size - section->PointerToRawData, from.view + section->PointerToRawData};
	}
	return TRUE;
}

static BOOL use_pieces(const table *map, DWORD64 at, BYTE *out, const BYTE *in, DWORD size, DWORD *done)
{
	const piece *pieces = map->items;
	DWORD count = 0;
	for (DWORD i = 0; i < map->count && !count; ++i)
		if (at >= pieces[i].start && at - pieces[i].start < pieces[i].size) {
			const DWORD64 rest = pieces[i].size - (at - pieces[i].start);
			BYTE *place = (BYTE *)pieces[i].bytes + (at - pieces[i].start);
			count = size < rest ? size : (DWORD)rest;
			memcpy(out ? out : place, out ? place : in, count);
		}
	if (done)
		*done = count;
	return count ? TRUE : set_error(ERROR_NOACCESS);
}

API(BOOL) RangeMapRead(PVOID map, DWORD64 at, PVOID out, DWORD size, DWORD flags, PDWORD done) { return use_pieces(map, at, out, NULL, size, done); }
API(BOOL) RangeMapWrite(PVOID map, DWORD64 at, PVOID in, DWORD size, DWORD flags, PDWORD done) { return use_pieces(map, at, NULL, in, size, done); }
