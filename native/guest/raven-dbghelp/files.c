/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"

/* Where symbol files, images and the files of source are looked for. */

typedef BOOL(CALLBACK *tree_callback)(PCWSTR path, PVOID context);

static BOOL is_file(const WCHAR *path)
{
	const DWORD attributes = GetFileAttributesW(path);
	return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL joined(WCHAR *out, const WCHAR *folder, const WCHAR *name)
{
	const int length = lstrlenW(folder);
	if (length + lstrlenW(name) + 2 > MAX_PATH)
		return FALSE;
	copy_wide(out, MAX_PATH, folder);
	if (length && folder[length - 1] != '\\' && folder[length - 1] != '/' && folder[length - 1] != ':')
		lstrcatW(out, L"\\");
	lstrcatW(out, name);
	return TRUE;
}

/* The next part of a path of folders. Of a symbol server's part (srv*folder*server, or cache*folder) the folders kept here count. */
static const WCHAR *next_folder(const WCHAR *path, WCHAR *folder, BOOL *store)
{
	int length = 0;
	while (*path == ';' || *path == '*')
		++path;
	if (!*path)
		return NULL;
	while (path[length] && path[length] != ';' && path[length] != '*')
		++length;
	copy_wide(folder, length + 1 < MAX_PATH ? (size_t)length + 1 : MAX_PATH, path);
	if (path[length] == '*' || (path > folder && path[-1] == '*'))
		*store = TRUE;
	return path + length;
}

static BOOL matches(const module *one, const WCHAR *path)
{
	DWORD size = 0, signature = 0, age = 0;
	GUID guid;
	BYTE *view = is_file(path) ? map_file(path, NULL, &size) : NULL;
	const BOOL same = view && pdb_identity(view, size, &guid, &signature, &age) && !memcmp(&guid, &one->guid, sizeof guid);
	if (view)
		UnmapViewOfFile(view);
	return same;
}

/* Where the compiler left the program database, beside the image, and in the folders of the search path, flat or as a store keeps them:
 * in a folder of the file's name, one named after its identity. */
BOOL find_pdb(const session *of, const module *one, WCHAR *found)
{
	WCHAR full[MAX_PATH], folder[MAX_PATH], stored[MAX_PATH * 2];
	BOOL store = FALSE;
	to_wide(full, MAX_PATH, one->code_view);
	const WCHAR *name = file_part(full);
	copy_wide(folder, MAX_PATH, one->image);
	((WCHAR *)file_part(folder))[0] = 0;
	if (joined(found, folder, name) && matches(one, found))
		return TRUE;
	copy_wide(found, MAX_PATH, full);
	if (name != full && matches(one, found))
		return TRUE;
	if (lstrlenW(name) < 128)
		wsprintfW(stored, L"%s\\%08X%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X%X\\%s", name, one->guid.Data1, one->guid.Data2, one->guid.Data3, one->guid.Data4[0],
			one->guid.Data4[1], one->guid.Data4[2], one->guid.Data4[3], one->guid.Data4[4], one->guid.Data4[5], one->guid.Data4[6], one->guid.Data4[7], one->age, name);
	else
		stored[0] = 0;
	for (const WCHAR *path = of->path; path && (path = next_folder(path, folder, &store));)
		if ((joined(found, folder, name) && matches(one, found)) || (stored[0] && joined(found, folder, stored) && matches(one, found)))
			return TRUE;
	return FALSE;
}

/* Looks through a folder and the ones in it. */
static BOOL search_tree(const WCHAR *root, const WCHAR *name, WCHAR *out, tree_callback callback, void *context, int depth)
{
	WIN32_FIND_DATAW entry;
	WCHAR path[MAX_PATH];
	BOOL found = FALSE;
	if (joined(path, root, name)) {
		const HANDLE files = FindFirstFileW(path, &entry);
		if (files != INVALID_HANDLE_VALUE) {
			do {
				if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !joined(path, root, entry.cFileName))
					continue;
				if (out)
					copy_wide(out, MAX_PATH, path);
				found = !callback || callback(path, context);
			} while (!found && FindNextFileW(files, &entry));
			FindClose(files);
		}
	}
	if (found || depth > 64 || !joined(path, root, L"*"))
		return found;
	const HANDLE folders = FindFirstFileW(path, &entry);
	if (folders == INVALID_HANDLE_VALUE)
		return FALSE;
	do
		if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && lstrcmpW(entry.cFileName, L".") &&
			lstrcmpW(entry.cFileName, L"..") && joined(path, root, entry.cFileName))
			found = search_tree(path, name, out, callback, context, depth + 1);
	while (!found && FindNextFileW(folders, &entry));
	FindClose(folders);
	return found;
}

API(BOOL) SearchTreeForFileW(PWSTR root, PWSTR name, PWSTR out) { return search_tree(root, name, out, NULL, NULL, 0); }

API(BOOL) SearchTreeForFile(PSTR root, PSTR name, PSTR out)
{
	WCHAR wide_root[MAX_PATH], wide_name[MAX_PATH], found[MAX_PATH];
	to_wide(wide_root, MAX_PATH, root);
	to_wide(wide_name, MAX_PATH, name);
	if (!search_tree(wide_root, wide_name, found, NULL, NULL, 0))
		return FALSE;
	to_ansi(out, MAX_PATH, found);
	return TRUE;
}

API(BOOL) EnumDirTreeW(HANDLE process, PCWSTR root, PCWSTR name, PWSTR out, tree_callback callback, PVOID context)
{
	return search_tree(root, name, out, callback, context, 0);
}

typedef struct narrow_visit {
	PENUMDIRTREE_CALLBACK callback;
	void *context;
} narrow_visit;

static BOOL CALLBACK visit_narrow(PCWSTR path, PVOID context)
{
	const narrow_visit *by = context;
	char narrow[MAX_PATH];
	to_ansi(narrow, MAX_PATH, path);
	return by->callback(narrow, by->context);
}

API(BOOL) EnumDirTree(HANDLE process, PSTR root, PSTR name, PSTR out, PENUMDIRTREE_CALLBACK callback, PVOID context)
{
	WCHAR wide_root[MAX_PATH], wide_name[MAX_PATH], found[MAX_PATH];
	narrow_visit by = {callback, context};
	to_wide(wide_root, MAX_PATH, root);
	to_wide(wide_name, MAX_PATH, name);
	if (!search_tree(wide_root, wide_name, found, callback ? visit_narrow : NULL, &by, 0))
		return FALSE;
	if (out)
		to_ansi(out, MAX_PATH, found);
	return TRUE;
}

/* Makes the folders of a path; what follows the last separator is a file's name. */
API(BOOL) MakeSureDirectoryPathExists(PCSTR path)
{
	char part[MAX_PATH];
	if (length_of(path) >= MAX_PATH)
		return set_error(ERROR_FILENAME_EXCED_RANGE);
	for (size_t i = 0; path[i]; ++i) {
		part[i] = path[i];
		part[i + 1] = 0;
		if ((path[i] != '\\' && path[i] != '/') || !i || path[i - 1] == ':' || path[i - 1] == '\\' || path[i - 1] == '/')
			continue;
		const DWORD attributes = GetFileAttributesA(part);
		if (attributes == INVALID_FILE_ATTRIBUTES ? !CreateDirectoryA(part, NULL) && GetLastError() != ERROR_ALREADY_EXISTS : !(attributes & FILE_ATTRIBUTE_DIRECTORY))
			return FALSE;
	}
	return TRUE;
}

/* A file in the folders of a path, which the caller may refuse; the callback answers FALSE for the one it takes. */
static BOOL find_in(const WCHAR *path, const WCHAR *name, WCHAR *found, PFINDFILEINPATHCALLBACKW callback, void *context)
{
	WCHAR folder[MAX_PATH];
	BOOL store = FALSE;
	name = file_part(name);
	while (path && (path = next_folder(path, folder, &store)))
		if (joined(found, folder, name) && is_file(found) && (!callback || !callback(found, context)))
			return TRUE;
	return set_error(ERROR_FILE_NOT_FOUND);
}

static WCHAR *session_path(HANDLE process)
{
	WCHAR *copy = NULL;
	lock_symbols();
	const session *of = session_of(process);
	if (of && (copy = grab(((SIZE_T)lstrlenW(of->path) + 1) * 2)))
		lstrcpyW(copy, of->path);
	unlock_symbols();
	return copy;
}

API(BOOL) SymFindFileInPathW(HANDLE process, PCWSTR path, PCWSTR name, PVOID id, DWORD two, DWORD three, DWORD flags, LPSTR found, PFINDFILEINPATHCALLBACKW callback,
	PVOID context)
{
	WCHAR *own = path ? NULL : session_path(process);
	/* The header gives this buffer narrow letters, though they are wide. */
	const BOOL done = (path || own) && find_in(path ? path : own, name, (WCHAR *)(void *)found, callback, context);
	release(own);
	return done;
}

typedef struct narrow_choice {
	PFINDFILEINPATHCALLBACK callback;
	void *context;
} narrow_choice;

static BOOL CALLBACK choose_narrow(PCWSTR path, PVOID context)
{
	const narrow_choice *by = context;
	char narrow[MAX_PATH];
	to_ansi(narrow, MAX_PATH, path);
	return by->callback(narrow, by->context);
}

API(BOOL) SymFindFileInPath(HANDLE process, PCSTR path, PCSTR name, PVOID id, DWORD two, DWORD three, DWORD flags, LPSTR found, PFINDFILEINPATHCALLBACK callback,
	PVOID context)
{
	narrow_choice by = {callback, context};
	WCHAR *own = path ? wide_copy(path) : session_path(process), wide_name[MAX_PATH], wide[MAX_PATH];
	to_wide(wide_name, MAX_PATH, name);
	const BOOL done = own && find_in(own, wide_name, wide, callback ? choose_narrow : NULL, &by);
	release(own);
	if (done)
		to_ansi(found, MAX_PATH, wide);
	return done;
}

API(BOOL) FindFileInPath(HANDLE process, PCSTR path, PCSTR name, PVOID id, DWORD two, DWORD three, DWORD flags, PSTR found)
{
	return SymFindFileInPath(process, path, name, id, two, three, flags, found, NULL, NULL);
}

API(BOOL) FindFileInSearchPath(HANDLE process, PCSTR path, PCSTR name, DWORD one, DWORD two, DWORD three, PSTR found)
{
	return SymFindFileInPath(process, path, name, NULL, two, three, 0, found, NULL, NULL);
}

static HANDLE open_found(const WCHAR *path)
{
	return CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

/* An image by its name in the folders of a path; the callback says whether an opened file is the one. */
API(HANDLE) FindExecutableImageExW(PCWSTR name, PCWSTR path, PWSTR found, PFIND_EXE_FILE_CALLBACKW callback, PVOID context)
{
	WCHAR folder[MAX_PATH];
	BOOL store = FALSE, first = TRUE;
	for (;;) {
		if (first)
			copy_wide(found, MAX_PATH, name);
		else if (!path || !(path = next_folder(path, folder, &store)))
			break;
		else if (!joined(found, folder, file_part(name)))
			continue;
		first = FALSE;
		const HANDLE file = is_file(found) ? open_found(found) : INVALID_HANDLE_VALUE;
		if (file == INVALID_HANDLE_VALUE)
			continue;
		if (!callback || callback(file, found, context))
			return file;
		CloseHandle(file);
	}
	found[0] = 0;
	SetLastError(ERROR_FILE_NOT_FOUND);
	return NULL;
}

typedef struct narrow_image {
	PFIND_EXE_FILE_CALLBACK callback;
	void *context;
} narrow_image;

static BOOL CALLBACK accept_narrow(HANDLE file, PCWSTR path, PVOID context)
{
	const narrow_image *by = context;
	char narrow[MAX_PATH];
	to_ansi(narrow, MAX_PATH, path);
	return by->callback(file, narrow, by->context);
}

API(HANDLE) FindExecutableImageEx(PCSTR name, PCSTR path, PSTR found, PFIND_EXE_FILE_CALLBACK callback, PVOID context)
{
	narrow_image by = {callback, context};
	WCHAR wide_name[MAX_PATH], wide[MAX_PATH], *wide_path = path ? wide_copy(path) : NULL;
	to_wide(wide_name, MAX_PATH, name);
	const HANDLE file = FindExecutableImageExW(wide_name, wide_path, wide, callback ? accept_narrow : NULL, &by);
	release(wide_path);
	to_ansi(found, MAX_PATH, wide);
	return file;
}

API(HANDLE) FindExecutableImage(PCSTR name, PCSTR path, PSTR found) { return FindExecutableImageEx(name, path, found, NULL, NULL); }

/* A file of symbols: as named, or one of that name in the path, in it under "symbols" and the kind of the image, or below that. */
API(HANDLE) FindDebugInfoFileExW(PCWSTR name, PCWSTR path, PWSTR found, PFIND_DEBUG_FILE_CALLBACKW callback, PVOID context)
{
	static const WCHAR *const places[] = {L"%s\\%s", L"%s\\%.8s\\%s", L"%s\\symbols\\%.8s\\%s"};
	WCHAR folder[MAX_PATH], out[1100];
	const WCHAR *file_name = file_part(name), *kind = file_name;
	BOOL store = FALSE;
	for (const WCHAR *at = file_name; *at; ++at)
		if (*at == '.')
			kind = at + 1;
	const HANDLE own = is_file(name) ? open_found(name) : INVALID_HANDLE_VALUE;
	if (own != INVALID_HANDLE_VALUE) {
		copy_wide(found, MAX_PATH, name);
		if (!callback || callback(own, name, context))
			return own;
		CloseHandle(own);
	}
	while (path && (path = next_folder(path, folder, &store)))
		for (int i = 0; i < 3; ++i) {
			if (lstrlenW(folder) + lstrlenW(file_name) + 24 >= MAX_PATH)
				continue;
			if (i)
				wsprintfW(out, places[i], folder, kind, file_name);
			else
				wsprintfW(out, places[i], folder, file_name);
			const HANDLE file = is_file(out) ? open_found(out) : INVALID_HANDLE_VALUE;
			if (file == INVALID_HANDLE_VALUE)
				continue;
			copy_wide(found, MAX_PATH, out);
			if (!callback || callback(file, out, context))
				return file;
			CloseHandle(file);
		}
	found[0] = 0;
	SetLastError(ERROR_FILE_NOT_FOUND);
	return NULL;
}

API(HANDLE) FindDebugInfoFileEx(PCSTR name, PCSTR path, PSTR found, PFIND_DEBUG_FILE_CALLBACK callback, PVOID context)
{
	narrow_image by = {(PFIND_EXE_FILE_CALLBACK)callback, context};
	WCHAR wide_name[MAX_PATH], wide[MAX_PATH], *wide_path = path ? wide_copy(path) : NULL;
	to_wide(wide_name, MAX_PATH, name);
	const HANDLE file = FindDebugInfoFileExW(wide_name, wide_path, wide, callback ? (PFIND_DEBUG_FILE_CALLBACKW)accept_narrow : NULL, &by);
	release(wide_path);
	to_ansi(found, MAX_PATH, wide);
	return file;
}

API(HANDLE) FindDebugInfoFile(PCSTR name, PCSTR path, PSTR found) { return FindDebugInfoFileEx(name, path, found, NULL, NULL); }

/* The folder symbols are kept in below the program's data. */
static WCHAR home[MAX_PATH];

static const WCHAR *home_folder(void)
{
	if (!home[0] && !GetEnvironmentVariableW(L"DBGHELP_HOMEDIR", home, MAX_PATH)) {
		if (!GetEnvironmentVariableW(L"ProgramData", home, MAX_PATH - 8))
			lstrcpyW(home, L"C:\\ProgramData");
		lstrcatW(home, L"\\Dbg");
	}
	return home;
}

API(PWCHAR) SymGetHomeDirectoryW(DWORD type, PWSTR out, size_t size)
{
	static const WCHAR *const below[] = {L"", L"sym", L"src"};
	WCHAR path[MAX_PATH];
	if (type > hdSrc || !joined(path, home_folder(), below[type]))
		return NULL;
	copy_wide(out, size, path);
	return out;
}

API(PCHAR) SymGetHomeDirectory(DWORD type, PSTR out, size_t size)
{
	WCHAR path[MAX_PATH];
	if (!SymGetHomeDirectoryW(type, path, MAX_PATH))
		return NULL;
	to_ansi(out, (int)size, path);
	return out;
}

API(PCHAR) SymSetHomeDirectoryW(HANDLE process, PCWSTR path)
{
	copy_wide(home, MAX_PATH, path ? path : L"");
	/* The header gives the result narrow letters, though they are wide. */
	return (PCHAR)(void *)home_folder();
}

API(PCHAR) SymSetHomeDirectory(HANDLE process, PCSTR path)
{
	static char narrow[MAX_PATH];
	to_wide(home, MAX_PATH, path ? path : "");
	to_ansi(narrow, MAX_PATH, home_folder());
	return narrow;
}

/* What a store of symbols files an image or a program database under. */
static BOOL index_file(const WCHAR *path, SYMSRV_INDEX_INFOW *out)
{
	DWORD size = 0;
	image from = {.view = map_file(path, NULL, &size)};
	const DWORD structure = out->sizeofstruct;
	if (!from.view)
		return set_error(ERROR_FILE_NOT_FOUND);
	from.view_size = size;
	memset(out, 0, sizeof *out);
	out->sizeofstruct = structure;
	copy_wide(out->file, ARRAYSIZE(out->file), file_part(path));
	BOOL known = pdb_identity(from.view, size, &out->guid, &out->sig, &out->age);
	if (!known && image_open(&from)) {
		const IMAGE_DATA_DIRECTORY *where = &from.directories[IMAGE_DIRECTORY_ENTRY_DEBUG];
		IMAGE_NT_HEADERS headers;
		IMAGE_DEBUG_DIRECTORY entry;
		known = TRUE;
		out->timestamp = from.stamp;
		out->size = from.size;
		if (image_read(&from, (DWORD)((const IMAGE_DOS_HEADER *)from.view)->e_lfanew, &headers, sizeof headers))
			out->stripped = (headers.FileHeader.Characteristics & IMAGE_FILE_DEBUG_STRIPPED) != 0;
		for (DWORD at = 0; at + sizeof entry <= where->Size && image_read(&from, where->VirtualAddress + at, &entry, sizeof entry); at += sizeof entry)
			if (entry.Type == IMAGE_DEBUG_TYPE_CODEVIEW && entry.SizeOfData >= 24 && entry.PointerToRawData <= size && entry.SizeOfData <= size - entry.PointerToRawData &&
				!memcmp(from.view + entry.PointerToRawData, "RSDS", 4)) {
				char name[MAX_PATH];
				memcpy(&out->guid, from.view + entry.PointerToRawData + 4, 16);
				memcpy(&out->age, from.view + entry.PointerToRawData + 20, 4);
				copy_text(name, entry.SizeOfData - 24 < sizeof name ? entry.SizeOfData - 24 : sizeof name, (const char *)from.view + entry.PointerToRawData + 24);
				to_wide(out->pdbfile, ARRAYSIZE(out->pdbfile), name);
			}
	}
	UnmapViewOfFile(from.view);
	return known ? TRUE : set_error(ERROR_BAD_FORMAT);
}

API(BOOL) SymSrvGetFileIndexInfoW(PCWSTR path, PSYMSRV_INDEX_INFOW out, DWORD flags)
{
	if (!path || !out || flags || out->sizeofstruct < sizeof *out)
		return set_error(ERROR_INVALID_PARAMETER);
	return index_file(path, out);
}

API(BOOL) SymSrvGetFileIndexInfo(PCSTR path, PSYMSRV_INDEX_INFO out, DWORD flags)
{
	if (!path || !out || flags || out->sizeofstruct < sizeof *out)
		return set_error(ERROR_INVALID_PARAMETER);
	WCHAR *wide = wide_copy(path);
	SYMSRV_INDEX_INFOW about = {.sizeofstruct = sizeof about};
	const BOOL done = wide && index_file(wide, &about);
	const DWORD error = GetLastError();
	release(wide);
	if (!done)
		return set_error(error);
	to_ansi(out->file, sizeof out->file, about.file);
	to_ansi(out->dbgfile, sizeof out->dbgfile, about.dbgfile);
	to_ansi(out->pdbfile, sizeof out->pdbfile, about.pdbfile);
	out->stripped = about.stripped;
	out->timestamp = about.timestamp;
	out->size = about.size;
	out->guid = about.guid;
	out->sig = about.sig;
	out->age = about.age;
	return TRUE;
}

/* The three numbers a file is stored under: its identity, or its date and size, and its age. */
API(BOOL) SymSrvGetFileIndexesW(PCWSTR path, GUID *id, PDWORD first, PDWORD second, DWORD flags)
{
	SYMSRV_INDEX_INFOW about = {.sizeofstruct = sizeof about};
	if (!index_file(path, &about))
		return FALSE;
	memset(id, 0, sizeof *id);
	if (about.timestamp) {
		id->Data1 = about.timestamp;
		*first = about.size;
		*second = 0;
	} else {
		*id = about.guid;
		*first = about.sig;
		*second = about.age;
	}
	return TRUE;
}

API(BOOL) SymSrvGetFileIndexes(PCSTR path, GUID *id, PDWORD first, PDWORD second, DWORD flags)
{
	WCHAR wide[MAX_PATH];
	to_wide(wide, MAX_PATH, path);
	return SymSrvGetFileIndexesW(wide, id, first, second, flags);
}

/* A store has a file of this name at its top. */
API(BOOL) SymSrvIsStoreW(HANDLE process, PCWSTR path)
{
	WCHAR mark[MAX_PATH];
	return path && ((joined(mark, path, L"pingme.txt") && is_file(mark)) || (joined(mark, path, L"000admin") && GetFileAttributesW(mark) != INVALID_FILE_ATTRIBUTES));
}

API(BOOL) SymSrvIsStore(HANDLE process, PCSTR path)
{
	WCHAR wide[MAX_PATH];
	if (path)
		to_wide(wide, MAX_PATH, path);
	return SymSrvIsStoreW(process, path ? wide : NULL);
}
