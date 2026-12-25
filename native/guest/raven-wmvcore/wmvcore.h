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

/* buffer.c */
HRESULT make_buffer(DWORD size, INSSBuffer **out);

/* profile.c: the streams of a file, or those a program puts together. */
typedef struct {
	IWMProfile3 face;
	IUnknown *outer;
	LONG references;
	WCHAR *name, *description;
	DWORD count;
	WMT_STORAGE_FORMAT storage;
	IWMStreamConfig *streams[MOST_STREAMS];
} profile;

void begin_profile(profile *self, IUnknown *outer);
void empty_profile(profile *self);
HRESULT add_stream(profile *self, WORD number, const WM_MEDIA_TYPE *type, DWORD bits_per_second);
HRESULT make_profile_manager(IWMProfileManager **out);

/* film.c: an open file and the streams that come out of it. */
typedef struct {
	RavenMediaStreamAbout about;
	RavenMediaChoice choice;
	WORD number;
	WMT_STREAM_SELECTION selection;
	/* Whether the program wants the samples as they are stored, and has buffers of its own for them. */
	BOOL compressed, own_buffers[2];
	WM_MEDIA_TYPE *stored, *output;
	IWMReaderAllocatorEx *allocators[2];
	BOOL waits, ended;
	RavenMediaSampleAbout next;
	QWORD frame;
} stream;

typedef struct {
	IUnknown *outer;
	IWMHeaderInfo3 header_face;
	IWMLanguageList language_face;
	IWMPacketSize2 packet_face;
	IWMReaderTimecode timecode_face;
	profile profile;
	source source;
	header header;
	HANDLE media, news;
	BYTE *buffer;
	BOOL opened, running;
	QWORD from, until, duration;
	DWORD count;
	stream *streams;
} film;

/* A sample on its way to the program. */
typedef struct {
	stream *stream;
	DWORD output;
	QWORD time, duration;
	DWORD flags;
	INSSBuffer *buffer;
} sample;

typedef HRESULT (*buffer_maker)(void *context, stream *stream, DWORD output, DWORD size, INSSBuffer **out);

void begin_film(film *self, IUnknown *outer);
HRESULT open_film(film *self, const WCHAR *name, IStream *from);
void close_film(film *self);
void *film_face(film *self, REFIID iid);
stream *stream_numbered(film *self, WORD number);
stream *output_numbered(film *self, DWORD number);
void film_range(film *self, QWORD from, LONGLONG duration);
/* The time of the next sample of a stream, or of the first of all of them for number 0. */
HRESULT film_next(film *self, WORD number, const HANDLE *stop, stream **out);
HRESULT film_take(film *self, stream *from, buffer_maker maker, void *context, sample *out);

HRESULT film_output(film *self, DWORD number, IWMOutputMediaProps **out);
HRESULT film_set_output(film *self, DWORD number, IWMOutputMediaProps *properties);
HRESULT film_accepts(film *self, DWORD number, IWMOutputMediaProps *properties);
HRESULT film_output_formats(film *self, DWORD number, DWORD *count);
HRESULT film_output_format(film *self, DWORD number, DWORD format, IWMOutputMediaProps **out);
HRESULT film_select(film *self, WORD count, const WORD *numbers, const WMT_STREAM_SELECTION *selections);
HRESULT film_selected(film *self, WORD number, WMT_STREAM_SELECTION *out);
HRESULT film_setting(film *self, DWORD number, const WCHAR *name, WMT_ATTR_DATATYPE *type, BYTE *value, WORD *length);
HRESULT film_set_setting(film *self, DWORD number, const WCHAR *name, WMT_ATTR_DATATYPE type, const BYTE *value, WORD length);

/* info.c: the faces of a film that tell of its header. */
extern const IWMHeaderInfo3Vtbl header_table;
extern const IWMLanguageListVtbl language_table;
extern const IWMPacketSize2Vtbl packet_table;
extern const IWMReaderTimecodeVtbl timecode_table;

/* sync.c, reader.c, editor.c */
HRESULT make_sync_reader(IWMSyncReader **out);
HRESULT make_reader(IWMReader **out);
HRESULT make_editor(IWMMetadataEditor **out);

/* Copies a text to the program: its length with the zero goes to `room` either way. */
static inline HRESULT give_text(const WCHAR *text, WCHAR *to, DWORD *room)
{
	const DWORD size = lstrlenW(text) + 1, given = room ? *room : 0;
	if (!room)
		return E_INVALIDARG;
	*room = size;
	if (!to)
		return S_OK;
	if (given < size)
		return NS_E_SDK_BUFFERTOOSMALL;
	memcpy(to, text, size * sizeof *text);
	return S_OK;
}

static inline WCHAR *copy_text(const WCHAR *text)
{
	const SIZE_T size = (lstrlenW(text) + 1) * sizeof *text;
	WCHAR *const made = LocalAlloc(LMEM_FIXED, size);
	if (made)
		memcpy(made, text, size);
	return made;
}
