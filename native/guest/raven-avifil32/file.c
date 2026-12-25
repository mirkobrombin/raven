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

static HRESULT read_stream(file *self, ULONGLONG at, ULONGLONG end, BYTE **index, DWORD *index_size)
{
	stream *const made = new_stream(self);
	if (!made)
		return AVIERR_MEMORY;
	while (at + CHUNK <= end) {
		DWORD head[2];
		BYTE *bytes;
		if (!read_at(self, at, head, sizeof head))
			break;
		at += CHUNK;
		if (!(bytes = load(self, at, head[1])))
			return AVIERR_FILEREAD;
		if (head[0] == ckidSTREAMHEADER) {
			AVISTREAMHEADER header;
			ZeroMemory(&header, sizeof header);
			CopyMemory(&header.fccType, bytes, at_most(head[1], sizeof header - CHUNK));
			made->info.fccType = header.fccType;
			made->info.fccHandler = header.fccHandler;
			made->info.dwFlags = header.dwFlags;
			made->info.wPriority = header.wPriority;
			made->info.wLanguage = header.wLanguage;
			made->info.dwInitialFrames = header.dwInitialFrames;
			made->info.dwScale = header.dwScale ? header.dwScale : 1;
			made->info.dwRate = header.dwRate ? header.dwRate : 1;
			made->info.dwStart = header.dwStart;
			made->info.dwSuggestedBufferSize = header.dwSuggestedBufferSize;
			made->info.dwQuality = header.dwQuality;
			made->info.dwSampleSize = header.dwSampleSize;
			SetRect(&made->info.rcFrame, header.rcFrame.left, header.rcFrame.top, header.rcFrame.right, header.rcFrame.bottom);
		} else if (head[0] == ckidSTREAMFORMAT) {
			made->format = bytes;
			made->format_size = head[1];
			bytes = NULL;
		} else if (head[0] == ckidSTREAMNAME) {
			MultiByteToWideChar(CP_ACP, 0, (const char *)bytes, -1, made->info.szName, ARRAYSIZE(made->info.szName) - 1);
		} else if (head[0] == FCC('i', 'n', 'd', 'x')) {
			*index = bytes;
			*index_size = head[1];
			bytes = NULL;
		} else if (head[0] != FCC('J', 'U', 'N', 'K')) {
			put_block(&made->extra, head[0], bytes, head[1]);
		}
		drop(bytes);
		at += (ULONGLONG)head[1] + (head[1] & 1);
	}
	if (made->info.fccType == streamtypeVIDEO && made->format && IsRectEmpty(&made->info.rcFrame))
		SetRect(&made->info.rcFrame, 0, 0, ((BITMAPINFOHEADER *)made->format)->biWidth, positive(((BITMAPINFOHEADER *)made->format)->biHeight));
	return AVIERR_OK;
}

/* The indexes of files past two gigabytes: one that says where the others are, and those with a place and a size for each chunk. */
static void read_standard(file *self, stream *to, const BYTE *bytes, DWORD size)
{
	const DWORD *const head = (const DWORD *)bytes;
	DWORD count;
	ULONGLONG base;
	if (size < 24 || LOWORD(head[0]) != 2)
		return;
	count = head[1];
	base = *(const UNALIGNED ULONGLONG *)(bytes + 12);
	for (DWORD index = 0; index < count && 24 + 8 * index + 8 <= size; ++index) {
		const DWORD *const item = head + 6 + 2 * index;
		add_entry(to, base + item[0], item[1] & 0x7FFFFFFF, item[1] >> 31 ? 0 : AVIIF_KEYFRAME);
	}
}

static void read_super(file *self, stream *to, const BYTE *bytes, DWORD size)
{
	const DWORD *const head = (const DWORD *)bytes;
	if (size < 24)
		return;
	/* The kind is in the fourth byte: a list of indexes, or the index itself. */
	if (bytes[3]) {
		read_standard(self, to, bytes, size);
		return;
	}
	for (DWORD index = 0; index < head[1] && 24 + 16 * index + 16 <= size; ++index) {
		const BYTE *const item = bytes + 24 + 16 * index;
		const DWORD length = *(const DWORD *)(item + 8);
		BYTE *const part = length > CHUNK ? load(self, *(const UNALIGNED ULONGLONG *)item, length) : NULL;
		if (part)
			read_standard(self, to, part + CHUNK, length - CHUNK);
		drop(part);
	}
}

static int digit(char character) { return character >= '0' && character <= '9' ? character - '0' : 99; }

static stream *stream_of_chunk(file *self, DWORD id)
{
	const UINT number = digit(LOBYTE(id)) * 10 + digit(HIBYTE(LOWORD(id)));
	return number < self->count ? self->streams[number] : NULL;
}
