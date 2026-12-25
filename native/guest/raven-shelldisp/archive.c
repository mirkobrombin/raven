/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell automation component: ZIP archives as folders (PKWARE's APPNOTE.TXT). They are read with the packaging component's reader; what is
 * added goes where the central directory was, and the directory is written again after it. */
#include "shelldisp.h"
#include "../raven-appx/appx.h"
#include <zlib.h>

BOOL archive_file(const WCHAR *path)
{
	const DWORD attributes = path && !lstrcmpiW(PathFindExtensionW(path), L".zip") ? GetFileAttributesW(path) : INVALID_FILE_ATTRIBUTES;
	return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

static appx_archive *open_archive(const WCHAR *path)
{
	IStream *stream;
	appx_archive *archive = NULL;
	if (FAILED(SHCreateStreamOnFileEx(path, STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, NULL, &stream)))
		return NULL;
	if (FAILED(appx_archive_open(stream, &archive)))
		archive = NULL;
	IStream_Release(stream);
	return archive;
}

/* The rest of an entry's name below a folder of the archive, or NULL when it is elsewhere. */
static const WCHAR *below(const WCHAR *name, const WCHAR *folder)
{
	const int length = lstrlenW(folder);
	if (!length)
		return name;
	return !StrCmpNIW(name, folder, length) && name[length] == L'/' ? name + length + 1 : NULL;
}

/* A name that would lead out of the folder it is taken to is no name. */
static BOOL stays_inside(const WCHAR *name)
{
	const WCHAR *at = name;
	if (*name == L'/' || *name == L'\\' || StrChrW(name, L':'))
		return FALSE;
	while (at) {
		if (at[0] == L'.' && at[1] == L'.' && (!at[2] || at[2] == L'/' || at[2] == L'\\'))
			return FALSE;
		at = StrPBrkW(at, L"/\\");
		if (at)
			++at;
	}
	return TRUE;
}

void archive_children(const WCHAR *path, const WCHAR *inner, places *out)
{
	appx_archive *const archive = open_archive(path);
	UINT32 index;
	int have;
	if (!archive)
		return;
	for (index = 0; index < archive->count; ++index) {
		const WCHAR *const rest = below(archive->entries[index].name, inner), *slash;
		WCHAR *name;
		BOOL seen = FALSE;
		if (!rest || !*rest || !stays_inside(rest))
			continue;
		slash = StrChrW(rest, L'/');
		if (!(name = text_of(archive->entries[index].name)))
			break;
		/* A folder shows once, whether it has an entry of its own or only files below it. */
		if (slash)
			name[slash - archive->entries[index].name] = 0;
		for (have = 0; slash && have < out->count && !seen; ++have)
			seen = !lstrcmpiW(out->all[have]->inner, name);
		if (!seen)
			places_add(out, place_inside(path, name, slash != NULL, slash ? 0 : archive->entries[index].size));
		release_memory(name);
	}
	appx_archive_release(archive);
}

/* ---- taking out ---- */

static HRESULT write_whole(const WCHAR *path, const BYTE *data, UINT64 size)
{
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	HRESULT status = S_OK;
	if (file == INVALID_HANDLE_VALUE)
		return HRESULT_FROM_WIN32(GetLastError());
	while (size && SUCCEEDED(status)) {
		DWORD written = 0;
		if (!WriteFile(file, data, (DWORD)min(size, 1 << 24), &written, NULL))
			status = HRESULT_FROM_WIN32(GetLastError());
		data += written;
		size -= written;
	}
	CloseHandle(file);
	return status;
}

HRESULT archive_extract(const place *from, const WCHAR *directory)
{
	appx_archive *const archive = open_archive(from->archive);
	const WCHAR *const last = StrRChrW(from->inner, NULL, L'/');
	/* The names below keep what comes after the folder of the one taken. */
	const SIZE_T skip = last ? (SIZE_T)(last - from->inner) + 1 : 0;
	HRESULT status = S_OK;
	UINT32 index;
	if (!archive)
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	for (index = 0; index < archive->count && SUCCEEDED(status); ++index) {
		appx_entry *const entry = &archive->entries[index];
		WCHAR *target, *at;
		BYTE *data;
		UINT64 size;
		if ((lstrcmpiW(entry->name, from->inner) && !below(entry->name, from->inner)) || !stays_inside(entry->name + skip))
			continue;
		if (!(target = joined(directory, L'\\', entry->name + skip))) {
			status = E_OUTOFMEMORY;
			break;
		}
		/* The folders on the way are made as they come; those that are there stay. */
		for (at = target + lstrlenW(directory) + 1; *at; ++at)
			if (*at == L'/') {
				*at = 0;
				CreateDirectoryW(target, NULL);
				*at = L'\\';
			}
		if (at[-1] != L'\\' && SUCCEEDED(status = appx_archive_extract(archive, entry, &data, &size))) {
			status = write_whole(target, data, size);
			HeapFree(GetProcessHeap(), 0, data);
		}
		release_memory(target);
	}
	appx_archive_release(archive);
	return status;
}

/* ---- putting in ---- */

typedef struct {
	HANDLE file;
	/* The central directory as it grows, and where the next entry goes. */
	BYTE *directory;
	DWORD size, room, count, at;
} builder;

static void put16(BYTE *at, DWORD value)
{
	at[0] = (BYTE)value;
	at[1] = (BYTE)(value >> 8);
}

static void put32(BYTE *at, DWORD value)
{
	put16(at, value);
	put16(at + 2, value >> 16);
}

static DWORD get32(const BYTE *at) { return at[0] | at[1] << 8 | at[2] << 16 | (DWORD)at[3] << 24; }

static BOOL move_and(HANDLE file, DWORD at, void *data, DWORD size, BOOL write)
{
	LARGE_INTEGER place;
	DWORD done;
	place.QuadPart = at;
	return SetFilePointerEx(file, place, NULL, FILE_BEGIN) && (write ? WriteFile(file, data, size, &done, NULL) : ReadFile(file, data, size, &done, NULL)) && done == size;
}
