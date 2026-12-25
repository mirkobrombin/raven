/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: a compiled help file, what it says of itself and the windows it defines. */
#include "hhctrl.h"

typedef struct archive archive;
struct archive {
	const struct {
		HRESULT (WINAPI *QueryInterface)(archive *self, REFIID riid, void **out);
		ULONG (WINAPI *AddRef)(archive *self);
		ULONG (WINAPI *Release)(archive *self);
		void *StgCreateDocfile, *StgCreateDocfileOnILockBytes, *StgIsStorageFile, *StgIsStorageILockBytes;
		HRESULT (WINAPI *StgOpenStorage)(archive *self, const WCHAR *name, IStorage *first, DWORD mode, SNB exclude, DWORD reserved, IStorage **out);
	} *methods;
};

static const GUID archive_class = {0x5d02926a, 0x212e, 0x11d0, {0x9d, 0xf9, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xec}};
static const GUID archive_face = {0x88cc31de, 0x27ab, 0x11d0, {0x9d, 0xf9, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xec}};

static window_type *types;

/* ---- finding the file ---- */

static BOOL is_file(const WCHAR *path)
{
	const DWORD attributes = GetFileAttributesW(path);
	return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

static WCHAR *find_file(const WCHAR *name)
{
	static const WCHAR key[] = L"Software\\Microsoft\\Windows\\HTML Help";
	WCHAR path[MAX_PATH], folder[MAX_PATH];
	const WCHAR *const plain = PathFindFileNameW(name);
	DWORD size = sizeof folder;
	if (GetFullPathNameW(name, MAX_PATH, path, NULL) < MAX_PATH && is_file(path))
		return copy_text(path);
	/* Beside the program, where its installer said, and with the help of Windows. */
	if (GetModuleFileNameW(NULL, folder, MAX_PATH) && PathRemoveFileSpecW(folder) && PathCombineW(path, folder, name) && is_file(path))
		return copy_text(path);
	if (!RegGetValueW(HKEY_LOCAL_MACHINE, key, plain, RRF_RT_REG_SZ, NULL, folder, &size)) {
		if (PathCombineW(path, folder, plain) && is_file(path))
			return copy_text(path);
		if (is_file(folder))
			return copy_text(folder);
	}
	GetWindowsDirectoryW(folder, MAX_PATH);
	if (PathAppendW(folder, L"Help") && PathCombineW(path, folder, plain) && is_file(path))
		return copy_text(path);
	return NULL;
}

void split_name(const WCHAR *name, WCHAR **file, WCHAR **topic, WCHAR **window)
{
	const WCHAR *end, *parts;
	*file = *topic = *window = NULL;
	if (!name)
		return;
	if (!StrCmpNIW(name, L"ms-its:", 7))
		name += 7;
	else if (!StrCmpNIW(name, L"its:", 4))
		name += 4;
	else if (!StrCmpNIW(name, L"mk:@MSITStore:", 14))
		name += 14;
	end = StrChrW(name, '>');
	if (end && end[1])
		*window = copy_text(end + 1);
	if (!end)
		end = name + lstrlenW(name);
	parts = StrStrW(name, L"::");
	if (parts && parts < end) {
		if (parts + 2 < end)
			*topic = copy_part(parts + 2, end - parts - 2);
		end = parts;
	}
	if (end > name)
		*file = copy_part(name, end - name);
}

/* ---- reading it ---- */
