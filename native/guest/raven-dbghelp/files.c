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
