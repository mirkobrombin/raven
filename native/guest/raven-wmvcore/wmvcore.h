/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven's wmvcore.dll: Windows Media files opened, described and read, with the host decoding what is in them. */
#pragma once

#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <strmif.h>
#include <amvideo.h>
#include <uuids.h>
#include <nserror.h>
#include <wmsdkidl.h>
#include <wmsbuffer.h>
#include "../../nt/raven_media.h"

#define EXPORT __declspec(dllexport)

enum { MOST_STREAMS = 63 };
/* What the types and the names of the header answer when the program's room is too small. */
#define ASF_BUFFER_TOO_SMALL ((HRESULT)0xc00d07d1)
#define ASF_NOT_FOUND ((HRESULT)0xc00d07f0)

static inline BOOL same(REFGUID left, REFGUID right) { return !memcmp(left, right, sizeof(GUID)); }

/* What a file says of itself or of one of its streams. */
typedef struct {
	WORD stream, language;
	WMT_ATTR_DATATYPE type;
	WCHAR *name;
	BYTE *value;
	DWORD length;
} attribute;

/* A moment with a name, or a command with its kind. */
typedef struct {
	QWORD time;
	WCHAR *name, *kind;
} mark;

typedef struct {
	WMT_CODEC_INFO_TYPE type;
	WCHAR *name, *description;
	BYTE *data;
	WORD size;
} codec;

/* A stream as the header of the file has it. */
typedef struct {
	WORD number;
	BOOL video;
	DWORD bits_per_second, size;
	BYTE *format;
} header_stream;

typedef struct {
	BOOL found, protected_content;
	QWORD duration;
	DWORD largest_packet, stream_count;
	WORD attribute_count, marker_count, script_count, codec_count;
	attribute *attributes;
	mark *markers, *scripts;
	codec *codecs;
	header_stream streams[MOST_STREAMS];
} header;

/* The bytes of a file, from the disk or from a stream of the program. */
typedef struct {
	HANDLE file;
	IStream *stream;
	UINT64 size;
} source;

DWORD read_source(const source *self, UINT64 offset, void *bytes, DWORD size);

/* asf.c */
void read_header(header *self, const source *from);
void free_header(header *self);
HRESULT keep_attribute(header *self, WORD stream, const WCHAR *name, WMT_ATTR_DATATYPE type, const void *value, DWORD length);

/* types.c */
void clear_type(WM_MEDIA_TYPE *type);
WM_MEDIA_TYPE *copy_type(const WM_MEDIA_TYPE *from);
/* The type of a stream as it is stored; the header says it better than the host when there is one. */
WM_MEDIA_TYPE *stored_type(const RavenMediaStreamAbout *about, const header_stream *stream);
/* The types a stream can be decoded into, one after the other. */
DWORD decoded_count(const RavenMediaStreamAbout *about);
WM_MEDIA_TYPE *decoded_type(const RavenMediaStreamAbout *about, DWORD index);
WM_MEDIA_TYPE *first_type(const RavenMediaStreamAbout *about);
/* What to ask the host for so that a stream comes out in a type; FALSE when it cannot. */
BOOL choose_type(const RavenMediaStreamAbout *about, const WM_MEDIA_TYPE *type, RavenMediaChoice *choice);
DWORD largest_sample(const WM_MEDIA_TYPE *type);
/* Copies a decoded picture, whose first line the program may want last. */
void copy_sample(const WM_MEDIA_TYPE *type, const BYTE *from, BYTE *to, DWORD size);
HRESULT make_properties(const WM_MEDIA_TYPE *type, IWMOutputMediaProps **out);
HRESULT give_type(const WM_MEDIA_TYPE *type, WM_MEDIA_TYPE *to, DWORD *size);
