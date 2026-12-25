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
