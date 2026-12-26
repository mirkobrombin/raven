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

/* Reads the end of the archive, which may have a comment after it, and its directory. */
static HRESULT builder_open(builder *self, const WCHAR *path)
{
	LARGE_INTEGER whole;
	BYTE *tail = NULL;
	DWORD size, index;
	HRESULT status = HRESULT_FROM_WIN32(ERROR_FILE_CORRUPT);
	self->file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (self->file == INVALID_HANDLE_VALUE)
		return HRESULT_FROM_WIN32(GetLastError());
	/* Beyond four gigabytes the directory has another form, which this does not write. */
	if (GetFileSizeEx(self->file, &whole) && whole.QuadPart >= 22 && !whole.HighPart) {
		size = min(whole.LowPart, 22 + 0xffff);
		tail = allocate(size);
		if (tail && move_and(self->file, whole.LowPart - size, tail, size, FALSE))
			for (index = size - 21; index-- > 0;) {
				if (get32(tail + index) != 0x06054b50)
					continue;
				self->count = tail[index + 10] | tail[index + 11] << 8;
				self->size = get32(tail + index + 12);
				self->at = get32(tail + index + 16);
				if (self->at > whole.LowPart || self->size > whole.LowPart - self->at)
					break;
				self->room = self->size + 65536;
				if ((self->directory = allocate(self->room)) && (!self->size || move_and(self->file, self->at, self->directory, self->size, FALSE)))
					status = S_OK;
				break;
			}
		release_memory(tail);
	}
	return status;
}

static HRESULT builder_close(builder *self, HRESULT status)
{
	BYTE end[22] = {0};
	if (SUCCEEDED(status)) {
		put32(end, 0x06054b50);
		put16(end + 8, self->count);
		put16(end + 10, self->count);
		put32(end + 12, self->size);
		put32(end + 16, self->at);
		if ((self->size && !move_and(self->file, self->at, self->directory, self->size, TRUE)) || !move_and(self->file, self->at + self->size, end, sizeof end, TRUE) ||
			!SetEndOfFile(self->file))
			status = HRESULT_FROM_WIN32(GetLastError());
	}
	if (self->file != INVALID_HANDLE_VALUE)
		CloseHandle(self->file);
	release_memory(self->directory);
	return status;
}

static voidpf take_memory(voidpf opaque, uInt items, uInt size) { return allocate((SIZE_T)items * size); }
static void leave_memory(voidpf opaque, voidpf address) { release_memory(address); }

/* One entry: its header, its data deflated when that is shorter, and its line of the directory. */
static HRESULT add_entry(builder *self, const WCHAR *name, const BYTE *data, DWORD size, const FILETIME *changed, BOOL folder)
{
	const int length = WideCharToMultiByte(CP_UTF8, 0, name, -1, NULL, 0, NULL, NULL) - 1;
	BYTE *const line = allocate(46 + length + 1), *packed = NULL, header[30] = {0};
	FILETIME local;
	WORD date = 0x21, time = 0;
	DWORD packed_size = size, check;
	HRESULT status = E_OUTOFMEMORY;
	z_stream stream = {.zalloc = take_memory, .zfree = leave_memory};
	if (!line)
		return status;
	WideCharToMultiByte(CP_UTF8, 0, name, -1, (char *)line + 46, length + 1, NULL, NULL);
	if (size && (packed = allocate(size)) && deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK) {
		stream.next_in = (BYTE *)data;
		stream.avail_in = size;
		stream.next_out = packed;
		stream.avail_out = size;
		if (deflate(&stream, Z_FINISH) == Z_STREAM_END && stream.total_out < size)
			packed_size = stream.total_out;
		deflateEnd(&stream);
	}
	check = size ? crc32(0, data, size) : 0;
	if (changed && FileTimeToLocalFileTime(changed, &local))
		FileTimeToDosDateTime(&local, &date, &time);
	/* The header and the line of the directory share what stands from the needed version to the size. */
	put32(line, 0x02014b50);
	put16(line + 4, 20);
	put16(line + 6, 20);
	put16(line + 8, 0x800);
	put16(line + 10, packed_size < size ? 8 : 0);
	put16(line + 12, time);
	put16(line + 14, date);
	put32(line + 16, check);
	put32(line + 20, packed_size);
	put32(line + 24, size);
	put16(line + 28, (DWORD)length);
	put32(line + 38, folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE);
	put32(line + 42, self->at);
	put32(header, 0x04034b50);
	memcpy(header + 4, line + 6, 26);
	if (self->size + 46 + length > self->room) {
		BYTE *const grown = allocate(self->room = self->room * 2 + length + 46);
		if (grown)
			memcpy(grown, self->directory, self->size);
		release_memory(self->directory);
		self->directory = grown;
	}
	if (self->directory) {
		if (self->at > 0xf0000000 - size || self->count == 0xffff)
			status = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
		else if (!move_and(self->file, self->at, header, sizeof header, TRUE) || !move_and(self->file, self->at + 30, line + 46, (DWORD)length, TRUE) ||
			(packed_size && !move_and(self->file, self->at + 30 + length, packed_size < size ? packed : (BYTE *)data, packed_size, TRUE)))
			status = HRESULT_FROM_WIN32(GetLastError());
		else {
			memcpy(self->directory + self->size, line, 46 + length);
			self->size += 46 + length;
			self->at += 30 + length + packed_size;
			++self->count;
			status = S_OK;
		}
	}
	release_memory(packed);
	release_memory(line);
	return status;
}

static HRESULT add_file(builder *self, const WCHAR *name, const WCHAR *path)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	LARGE_INTEGER size;
	FILETIME changed;
	BYTE *data;
	HRESULT status;
	if (file == INVALID_HANDLE_VALUE)
		return HRESULT_FROM_WIN32(GetLastError());
	if (!GetFileSizeEx(file, &size) || !GetFileTime(file, NULL, NULL, &changed))
		status = HRESULT_FROM_WIN32(GetLastError());
	else if (size.HighPart)
		status = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
	else if (!(data = allocate(size.LowPart + 1)))
		status = E_OUTOFMEMORY;
	else {
		DWORD done = 0;
		status = ReadFile(file, data, size.LowPart, &done, NULL) && done == size.LowPart ? add_entry(self, name, data, size.LowPart, &changed, FALSE) : E_FAIL;
		release_memory(data);
	}
	CloseHandle(file);
	return status;
}

static HRESULT add_directory(builder *self, const WCHAR *name, const WCHAR *path)
{
	WCHAR *const pattern = joined(path, L'\\', L"*"), *const own = joined(name, 0, L"/");
	WIN32_FIND_DATAW found;
	HANDLE walk;
	HRESULT status = S_OK;
	BOOL empty = TRUE;
	if (!pattern || !own)
		status = E_OUTOFMEMORY;
	else if ((walk = FindFirstFileW(pattern, &found)) != INVALID_HANDLE_VALUE) {
		do {
			WCHAR *inner, *outer;
			if (!lstrcmpW(found.cFileName, L".") || !lstrcmpW(found.cFileName, L".."))
				continue;
			empty = FALSE;
			inner = joined(name, L'/', found.cFileName);
			outer = joined(path, L'\\', found.cFileName);
			status = !inner || !outer ? E_OUTOFMEMORY : found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? add_directory(self, inner, outer) : add_file(self, inner, outer);
			release_memory(inner);
			release_memory(outer);
		} while (SUCCEEDED(status) && FindNextFileW(walk, &found));
		FindClose(walk);
	}
	/* Only an empty folder needs an entry of its own. */
	if (SUCCEEDED(status) && empty)
		status = add_entry(self, own, NULL, 0, NULL, TRUE);
	release_memory(pattern);
	release_memory(own);
	return status;
}

HRESULT archive_add(const WCHAR *archive, const WCHAR *inner, const WCHAR *path)
{
	const DWORD attributes = GetFileAttributesW(path);
	builder self = {INVALID_HANDLE_VALUE};
	WCHAR *name;
	HRESULT status;
	if (attributes == INVALID_FILE_ATTRIBUTES)
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	if (!(name = joined(inner, L'/', PathFindFileNameW(path))))
		return E_OUTOFMEMORY;
	status = builder_open(&self, archive);
	if (SUCCEEDED(status)) {
		status = attributes & FILE_ATTRIBUTE_DIRECTORY ? add_directory(&self, name, path) : add_file(&self, name, path);
		/* What was put in before a failure stays, with a directory that knows it. */
		if (FAILED(builder_close(&self, S_OK)) && SUCCEEDED(status))
			status = E_FAIL;
	} else {
		builder_close(&self, status);
	}
	release_memory(name);
	return status;
}
