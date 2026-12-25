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
