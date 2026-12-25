/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of avifil32.dll share. */
#ifndef RAVEN_AVIFIL32_H
#define RAVEN_AVIFIL32_H

#define COBJMACROS
#include <windows.h>
#include <mmsystem.h>
#include <vfw.h>
#include <mmreg.h>
#include <msacm.h>

#define EXPORT __declspec(dllexport)

/* vfw.h has no short names for the methods of its interfaces. */
#define IAVIFile_QueryInterface(self, iid, out) (self)->lpVtbl->QueryInterface(self, iid, out)
#define IAVIFile_AddRef(self) (self)->lpVtbl->AddRef(self)
#define IAVIFile_Release(self) (self)->lpVtbl->Release(self)
#define IAVIStream_QueryInterface(self, iid, out) (self)->lpVtbl->QueryInterface(self, iid, out)
#define IAVIStream_AddRef(self) (self)->lpVtbl->AddRef(self)
#define IAVIStream_Release(self) (self)->lpVtbl->Release(self)

static inline LONG positive(LONG value) { return value < 0 ? -value : value; }
static inline void *grab(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
static inline void *regrab(void *memory, SIZE_T size)
{
	return memory ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, memory, size) : grab(size);
}
static inline void drop(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

static inline LONG at_most(LONG value, LONG limit) { return value < limit ? value : limit; }

/* The bytes of a DIB's header with its colors, and of its picture. */
DWORD dib_header(const BITMAPINFOHEADER *format);
DWORD dib_bits(const BITMAPINFOHEADER *format);

/* The format of a stream at a place; the caller drops it. */
void *stream_format(IAVIStream *stream, LONG position, LONG *size);

/* A file of this library: an AVI file, or a WAV file as a file of one stream. */
HRESULT open_file(const WCHAR *path, UINT mode, BOOL wave, IAVIFile **out);
/* An AVI file that goes when its last user does; one from the bytes of a whole AVI or WAV file. */
HRESULT temporary_file(IAVIFile **out);
HRESULT file_of_bytes(const void *bytes, DWORD size, IAVIFile **out);
/* A file nothing is in yet, for IPersistFile::Load. */
HRESULT empty_file(REFIID iid, void **out);
/* The bytes of a file of this library as they are on the disk once it is whole; NULL when the file is of another one. */
HGLOBAL bytes_of_file(IAVIFile *file);

/* The streams, one after the other in time, into a file. */
HRESULT copy_streams(IAVIFile *to, int count, IAVIStream **from, AVICOMPRESSOPTIONS *const *options, AVISAVECALLBACK progress);
/* The sound of a stream in another format. */
HRESULT convert_sound(IAVIStream **out, IAVIStream *source, const AVISTREAMINFOW *info, const AVICOMPRESSOPTIONS *options);

#endif
