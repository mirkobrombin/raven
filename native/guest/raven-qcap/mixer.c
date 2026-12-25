/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the filter that makes an AVI file of streams. The chunks go out as the samples come in, whatever interleaving
 * is asked for; the header goes out once empty and again with its counts when all has ended or the graph stops.
 *
 * The file is one RIFF of up to 4 GB with the index at its end, as AVI was before its extension. */
#include "qcap.h"
#include <stddef.h>
#include <vfw.h>

enum { HEADER_BYTES = 2048, PART_BYTES = 65536, MOST_INPUTS = 32, KEY_FRAME = 0x10, HAS_INDEX = 0x10, INTERLEAVED = 0x100 };
#define LARGEST_FILE 0xfff00000ull

typedef struct {
	pin pin;
	/* The number of the stream in the file while the graph is not stopped. */
	int number;
	DWORD chunks, largest, start;
	ULONGLONG bytes;
} input;

typedef struct {
	DWORD id, flags, offset, size;
} index_entry;

typedef struct {
	filter filter;
	IConfigAviMux config;
	IConfigInterleaving interleaving;
	IUnknown *seeking;
	LONG master;
	BOOL old_index;
	InterleavingMode mode;
	REFERENCE_TIME every, before;
	/* Held while a chunk is written. */
	CRITICAL_SECTION lock;
	ULONGLONG position;
	index_entry *index;
	DWORD used, room;
	BOOL begun, done;
} mixer;

static ULONG reference_mixer(mixer *self) { return reference_filter(&self->filter); }
static ULONG release_mixer(mixer *self) { return release_filter(&self->filter); }
static HRESULT query_mixer(mixer *self, REFIID iid, void **out) { return query_filter(&self->filter, iid, out); }
FACE_OF(mixer, IConfigAviMux, config, query_mixer, reference_mixer, release_mixer)
FACE_OF(mixer, IConfigInterleaving, interleaving, query_mixer, reference_mixer, release_mixer)

static input *input_at(const mixer *self, ULONG index) { return (input *)self->filter.pins[index + 1]; }
static ULONG inputs(const mixer *self) { return self->filter.count - 1; }

/* ---- what the program sets ---- */

static HRESULT WINAPI config_set_master(IConfigAviMux *self, LONG stream)
{
	mixer *const mine = of_config(self);
	if (stream < -1)
		return E_INVALIDARG;
	mine->master = stream;
	return S_OK;
}
static HRESULT WINAPI config_master(IConfigAviMux *self, LONG *out) { return out ? (*out = of_config(self)->master, S_OK) : E_POINTER; }
static HRESULT WINAPI config_set_index(IConfigAviMux *self, BOOL old) { return of_config(self)->old_index = old, S_OK; }
static HRESULT WINAPI config_index(IConfigAviMux *self, BOOL *out) { return out ? (*out = of_config(self)->old_index, S_OK) : E_POINTER; }
static IConfigAviMuxVtbl config_table = {config_query, config_reference, config_release, config_set_master, config_master, config_set_index, config_index};

static HRESULT WINAPI interleaving_set_mode(IConfigInterleaving *self, InterleavingMode mode)
{
	mixer *const mine = of_interleaving(self);
	if ((ULONG)mode > INTERLEAVE_NONE_BUFFERED)
		return E_INVALIDARG;
	if (mine->filter.state != State_Stopped)
		return VFW_E_NOT_STOPPED;
	mine->mode = mode;
	return S_OK;
}
static HRESULT WINAPI interleaving_mode(IConfigInterleaving *self, InterleavingMode *out) { return out ? (*out = of_interleaving(self)->mode, S_OK) : E_POINTER; }
static HRESULT WINAPI interleaving_set(IConfigInterleaving *self, const REFERENCE_TIME *every, const REFERENCE_TIME *before)
{
	mixer *const mine = of_interleaving(self);
	if (!every || !before)
		return E_POINTER;
	if (*every <= 0 || *before < 0)
		return E_INVALIDARG;
	mine->every = *every;
	mine->before = *before;
	return S_OK;
}
static HRESULT WINAPI interleaving_get(IConfigInterleaving *self, REFERENCE_TIME *every, REFERENCE_TIME *before)
{
	if (every)
		*every = of_interleaving(self)->every;
	if (before)
		*before = of_interleaving(self)->before;
	return S_OK;
}
static IConfigInterleavingVtbl interleaving_table = {interleaving_query, interleaving_reference, interleaving_release, interleaving_set_mode, interleaving_mode, interleaving_set, interleaving_get};

/* ---- the bytes that go out ---- */

/* Bytes at a position of the file, in as many samples as they need. */
static HRESULT emit(mixer *self, ULONGLONG position, const void *from, DWORD size)
{
	pin *const out = self->filter.pins[0];
	const BYTE *bytes = from;
	HRESULT status = S_OK;
	while (size && status == S_OK) {
		IMediaSample *sample;
		BYTE *to;
		if (FAILED(status = take_buffer(out, &sample)))
			return status;
		if (SUCCEEDED(status = IMediaSample_GetPointer(sample, &to))) {
			const DWORD part = min(size, (DWORD)IMediaSample_GetSize(sample));
			REFERENCE_TIME start = position, stop = position + part;
			memcpy(to, bytes, part);
			IMediaSample_SetActualDataLength(sample, part);
			IMediaSample_SetTime(sample, &start, &stop);
			IMediaSample_SetSyncPoint(sample, TRUE);
			status = deliver(out, sample);
			bytes += part, position += part, size -= part;
		}
		IMediaSample_Release(sample);
	}
	return status;
}

/* The same once the graph has stopped, when samples are no longer taken. */
static HRESULT patch(IStream *file, ULONGLONG position, const void *from, DWORD size)
{
	const LARGE_INTEGER at = {.QuadPart = position};
	const HRESULT status = IStream_Seek(file, at, STREAM_SEEK_SET, NULL);
	return FAILED(status) ? status : IStream_Write(file, from, size, NULL);
}
static HRESULT put(mixer *self, IStream *file, ULONGLONG position, const void *from, DWORD size) { return file ? patch(file, position, from, size) : emit(self, position, from, size); }

/* ---- the header ---- */

typedef struct {
	BYTE bytes[HEADER_BYTES];
	DWORD used;
} header;

/* What does not fit is counted and left out. */
static void add(header *to, const void *from, DWORD size)
{
	if (to->used + size <= sizeof to->bytes)
		memcpy(to->bytes + to->used, from, size);
	to->used += size;
}
static void add_word(header *to, DWORD value) { add(to, &value, sizeof value); }
static DWORD open_chunk(header *to, DWORD id) { return add_word(to, id), add_word(to, 0), to->used; }
static DWORD open_list(header *to, DWORD kind)
{
	const DWORD at = open_chunk(to, FOURCC_LIST);
	add_word(to, kind);
	return at;
}
static void close_chunk(header *to, DWORD at)
{
	const DWORD size = to->used - at;
	if (at <= sizeof to->bytes)
		memcpy(to->bytes + at - 4, &size, 4);
	if (size & 1)
		add(to, "", 1);
}

static const VIDEOINFOHEADER *video_of(const input *self) { return same(&self->pin.type.majortype, &MEDIATYPE_Video) ? (const VIDEOINFOHEADER *)self->pin.type.pbFormat : NULL; }
static REFERENCE_TIME frame_time(const VIDEOINFOHEADER *video) { return video->AvgTimePerFrame > 0 ? video->AvgTimePerFrame : 333333; }

static void add_stream(header *to, const input *from)
{
	const VIDEOINFOHEADER *const video = video_of(from);
	const WAVEFORMATEX *const wave = (const WAVEFORMATEX *)from->pin.type.pbFormat;
	AVIStreamHeader about = {.fccType = video ? streamtypeVIDEO : streamtypeAUDIO, .dwStart = from->start, .dwSuggestedBufferSize = from->largest, .dwQuality = (DWORD)-1};
	const DWORD list = open_list(to, listtypeSTREAMHEADER);
	if (video) {
		about.fccHandler = video->bmiHeader.biCompression == BI_RGB ? mmioFOURCC('D', 'I', 'B', ' ') : video->bmiHeader.biCompression;
		about.dwScale = (DWORD)frame_time(video);
		about.dwRate = 10000000;
		about.dwLength = from->chunks;
		about.rcFrame.right = (SHORT)video->bmiHeader.biWidth;
		about.rcFrame.bottom = (SHORT)magnitude(video->bmiHeader.biHeight);
	} else {
		about.dwScale = about.dwSampleSize = max(wave->nBlockAlign, 1);
		about.dwRate = wave->nAvgBytesPerSec;
		about.dwLength = (DWORD)(from->bytes / about.dwSampleSize);
	}
	DWORD at = open_chunk(to, ckidSTREAMHEADER);
	add(to, &about, sizeof about);
	close_chunk(to, at);
	at = open_chunk(to, ckidSTREAMFORMAT);
	if (video)
		add(to, &video->bmiHeader, from->pin.type.cbFormat - offsetof(VIDEOINFOHEADER, bmiHeader));
	else
		add(to, wave, from->pin.type.cbFormat);
	close_chunk(to, at);
	close_chunk(to, list);
}
