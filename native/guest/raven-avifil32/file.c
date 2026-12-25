/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* AVI and WAV files. A file keeps the place of every chunk of its streams; what is written goes after the last chunk, and the headers and the
   index are written when the last user lets the file go. */
#include <initguid.h>
#include "avi.h"
#include <aviriff.h>

#define STREAMS 32
#define HEADER_STEP 2048
#define CHUNK 8
#define FCC(a, b, c, d) MAKEFOURCC(a, b, c, d)

typedef struct {
	ULONGLONG offset;
	DWORD size, flags;
	LONG first;
} entry;

/* Bytes under a name, as the header lists hold them. */
typedef struct {
	DWORD id;
	LONG size;
	BYTE *bytes;
} block;

typedef struct {
	block *items;
	UINT count;
} blocks;

typedef struct file file;

typedef struct {
	IAVIStream face;
	LONG references;
	file *owner;
	AVISTREAMINFOW info;
	BYTE *format;
	LONG format_size;
	blocks extra;
	entry *entries;
	UINT count, room;
	LONG samples;
} stream;

struct file {
	IAVIFile face;
	IPersistFile saved;
	LONG references;
	CRITICAL_SECTION guard;
	HANDLE handle;
	WCHAR path[MAX_PATH];
	BOOL wave, writable, changed;
	DWORD flags, frame_time;
	stream *streams[STREAMS];
	UINT count;
	blocks extra;
	/* Where the chunks begin and where the next one goes. */
	ULONGLONG data, end;
};

#define FILE_OF(face) ((file *)(face))
#define STREAM_OF(face) ((stream *)(face))

/* ---- Bytes of the file ---- */

static BOOL read_at(file *self, ULONGLONG offset, void *bytes, DWORD size)
{
	LARGE_INTEGER place;
	DWORD done;
	place.QuadPart = (LONGLONG)offset;
	return SetFilePointerEx(self->handle, place, NULL, FILE_BEGIN) && ReadFile(self->handle, bytes, size, &done, NULL) && done == size;
}

static BOOL write_at(file *self, ULONGLONG offset, const void *bytes, DWORD size)
{
	LARGE_INTEGER place;
	DWORD done;
	place.QuadPart = (LONGLONG)offset;
	return SetFilePointerEx(self->handle, place, NULL, FILE_BEGIN) && WriteFile(self->handle, bytes, size, &done, NULL) && done == size;
}

static HRESULT put_block(blocks *list, DWORD id, const void *bytes, LONG size)
{
	block *items;
	BYTE *copy;
	UINT index;
	if (!bytes || size < 0)
		return AVIERR_BADPARAM;
	for (index = 0; index < list->count && list->items[index].id != id; ++index)
		;
	if (!(copy = grab(size ? size : 1)))
		return AVIERR_MEMORY;
	CopyMemory(copy, bytes, size);
	if (index == list->count) {
		if (!(items = regrab(list->items, (index + 1) * sizeof *items))) {
			drop(copy);
			return AVIERR_MEMORY;
		}
		list->items = items;
		++list->count;
	}
	drop(list->items[index].bytes);
	list->items[index].id = id;
	list->items[index].bytes = copy;
	list->items[index].size = size;
	return AVIERR_OK;
}

static HRESULT get_block(const blocks *list, DWORD id, void *bytes, LONG *size)
{
	for (UINT index = 0; index < list->count; ++index) {
		const block *const item = &list->items[index];
		if (item->id != id)
			continue;
		const LONG room = *size;
		*size = item->size;
		if (!bytes)
			return AVIERR_OK;
		CopyMemory(bytes, item->bytes, at_most(room, item->size));
		return room < item->size ? AVIERR_BUFFERTOOSMALL : AVIERR_OK;
	}
	*size = 0;
	return AVIERR_NODATA;
}

static void drop_blocks(blocks *list)
{
	for (UINT index = 0; index < list->count; ++index)
		drop(list->items[index].bytes);
	drop(list->items);
	list->items = NULL;
	list->count = 0;
}

static BOOL add_entry(stream *self, ULONGLONG offset, DWORD size, DWORD flags)
{
	if (self->count == self->room) {
		const UINT room = self->room ? 2 * self->room : 256;
		entry *const entries = regrab(self->entries, room * sizeof *entries);
		if (!entries)
			return FALSE;
		self->entries = entries;
		self->room = room;
	}
	self->entries[self->count].offset = offset;
	self->entries[self->count].size = size;
	self->entries[self->count].flags = flags;
	self->entries[self->count++].first = self->samples;
	self->samples += self->info.dwSampleSize ? size / self->info.dwSampleSize : 1;
	self->info.dwLength = self->samples;
	if (size > self->info.dwSuggestedBufferSize)
		self->info.dwSuggestedBufferSize = size;
	return TRUE;
}

/* ---- Reading what a file holds ---- */

static stream *new_stream(file *self);

static BYTE *load(file *self, ULONGLONG offset, DWORD size)
{
	BYTE *const bytes = size < 0x4000000 ? grab(size + 1) : NULL;
	if (bytes && read_at(self, offset, bytes, size))
		return bytes;
	drop(bytes);
	return NULL;
}
