/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the filter that makes an AVI file of streams. The chunks go out as the samples come in, whatever interleaving
 * is asked for; the header goes out once empty and again with its counts when all has ended or the graph stops.
 *
 * The file is a row of RIFFs, each with an index of its chunks for every stream, which the header knows the places of. The first one is
 * short enough for programs that know nothing of the others, and has the older index as well unless the program wants none. */
#include "qcap.h"
#include <stddef.h>
#include <vfw.h>

enum { HEADER_STEP = 2048, PART_BYTES = 65536, MOST_INPUTS = 32, KEY_FRAME = 0x10, HAS_INDEX = 0x10, INTERLEAVED = 0x100, MOST_RIFFS = 256, RIFF_HEAD = 24,
	INDEX_OF_INDEXES = 0, INDEX_OF_CHUNKS = 1 };
#define FIRST_RIFF 0x40000000ull
#define NEXT_RIFF 0x7ff00000ull
#define NOT_KEY 0x80000000u

typedef struct {
	pin pin;
	/* The number of the stream in the file while the graph is not stopped. */
	int number;
	DWORD chunks, largest, start;
	ULONGLONG bytes;
	/* The indexes of its chunks, one in each RIFF, and what it had where this RIFF starts and where the first one ended. */
	struct {
		ULONGLONG offset;
		DWORD size, duration;
	} *indexes;
	DWORD index_count, chunks_before, first_chunks;
	ULONGLONG bytes_before;
} input;

typedef struct {
	ULONGLONG at;
	DWORD id, flags, size;
} index_entry;

typedef struct {
	DWORD id, flags, offset, size;
} old_entry;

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
	/* The chunks of the RIFF being written, and where it starts. */
	index_entry *index;
	DWORD used, room;
	ULONGLONG riff;
	/* How long the header is, and where the first RIFF ends and the list of chunks in it. */
	DWORD header, riffs;
	ULONGLONG first_end, first_list_end;
	BOOL begun, done, old_wanted;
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
	BYTE *bytes;
	DWORD room, used;
} header;

/* What does not fit is counted and left out. */
static void add(header *to, const void *from, DWORD size)
{
	if (from && to->used + size <= to->room)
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
	if (at <= to->room)
		memcpy(to->bytes + at - 4, &size, 4);
	if (size & 1)
		add(to, "", 1);
}

static const VIDEOINFOHEADER *video_of(const input *self) { return same(&self->pin.type.majortype, &MEDIATYPE_Video) ? (const VIDEOINFOHEADER *)self->pin.type.pbFormat : NULL; }
static REFERENCE_TIME frame_time(const VIDEOINFOHEADER *video) { return video->AvgTimePerFrame > 0 ? video->AvgTimePerFrame : 333333; }

static DWORD chunk_id(const input *from)
{
	const VIDEOINFOHEADER *const video = video_of(from);
	const WORD kind = !video ? cktypeWAVEbytes : video->bmiHeader.biCompression == BI_RGB ? cktypeDIBbits : cktypeDIBcompressed;
	return MAKEAVICKID(kind, from->number);
}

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
	/* Where the indexes are: four words to an entry. */
	at = open_chunk(to, mmioFOURCC('i', 'n', 'd', 'x'));
	add_word(to, 4 | INDEX_OF_INDEXES << 24);
	add_word(to, from->index_count);
	add_word(to, chunk_id(from));
	add(to, NULL, 3 * sizeof(DWORD));
	add(to, from->indexes, from->index_count * sizeof *from->indexes);
	add(to, NULL, (MOST_RIFFS - from->index_count) * sizeof *from->indexes);
	close_chunk(to, at);
	close_chunk(to, list);
}

/* From the start of the file to the list of chunks. */
static void add_header(header *to, mixer *self)
{
	MainAVIHeader about = {.dwPaddingGranularity = 0, .dwFlags = (self->old_wanted ? HAS_INDEX : 0) | INTERLEAVED};
	ULONGLONG rate = 0;
	DWORD frames = 0;
	for (ULONG at = 0; at < inputs(self); ++at) {
		const input *const from = input_at(self, at);
		const VIDEOINFOHEADER *const video = from->number >= 0 ? video_of(from) : NULL;
		if (from->number < 0)
			continue;
		++about.dwStreams;
		about.dwSuggestedBufferSize = max(about.dwSuggestedBufferSize, from->largest);
		if (!video) {
			rate += ((const WAVEFORMATEX *)from->pin.type.pbFormat)->nAvgBytesPerSec;
			continue;
		}
		rate += (ULONGLONG)from->largest * 10000000 / frame_time(video);
		if (!about.dwMicroSecPerFrame) {
			about.dwMicroSecPerFrame = (DWORD)(frame_time(video) / 10);
			about.dwTotalFrames = from->first_chunks;
			about.dwWidth = video->bmiHeader.biWidth;
			about.dwHeight = magnitude(video->bmiHeader.biHeight);
			frames = from->chunks;
		}
	}
	about.dwMaxBytesPerSec = (DWORD)min(rate, 0xffffffff);
	add_word(to, FOURCC_RIFF);
	add_word(to, (DWORD)(self->first_end - 8));
	add_word(to, formtypeAVI);
	const DWORD list = open_list(to, listtypeAVIHEADER);
	DWORD chunk = open_chunk(to, ckidAVIMAINHDR);
	add(to, &about, sizeof about);
	close_chunk(to, chunk);
	for (ULONG at = 0; at < inputs(self); ++at)
		if (input_at(self, at)->number >= 0)
			add_stream(to, input_at(self, at));
	/* The frames of all RIFFs; the main header counts those of the first. */
	const DWORD more = open_list(to, mmioFOURCC('o', 'd', 'm', 'l'));
	chunk = open_chunk(to, mmioFOURCC('d', 'm', 'l', 'h'));
	add_word(to, frames);
	add(to, NULL, 61 * sizeof(DWORD));
	close_chunk(to, chunk);
	close_chunk(to, more);
	close_chunk(to, list);
}

/* The size the header will have, with empty space up to the list of chunks. */
static void measure_header(mixer *self)
{
	header counted = {0};
	add_header(&counted, self);
	self->header = (counted.used + 8 + 12 + HEADER_STEP - 1) / HEADER_STEP * HEADER_STEP;
}

static HRESULT write_header(mixer *self, IStream *file)
{
	header made = {LocalAlloc(LPTR, self->header), self->header, 0};
	if (!made.bytes)
		return E_OUTOFMEMORY;
	add_header(&made, self);
	const DWORD padding = open_chunk(&made, ckidAVIPADDING);
	made.used = self->header - 12;
	close_chunk(&made, padding);
	add_word(&made, FOURCC_LIST);
	add_word(&made, (DWORD)(self->first_list_end - self->header + 4));
	add_word(&made, listtypeAVIMOVIE);
	const HRESULT status = put(self, file, 0, made.bytes, self->header);
	LocalFree(made.bytes);
	return status;
}

/* ---- the chunks ---- */

static BOOL keep_index(mixer *self, index_entry entry)
{
	if (self->used == self->room) {
		const DWORD room = self->room ? self->room * 2 : 1024;
		index_entry *const grown = self->index ? HeapReAlloc(GetProcessHeap(), 0, self->index, room * sizeof *grown) : HeapAlloc(GetProcessHeap(), 0, room * sizeof *grown);
		if (!grown)
			return FALSE;
		self->index = grown;
		self->room = room;
	}
	self->index[self->used++] = entry;
	return TRUE;
}

/* An index of the chunks one stream has in this RIFF, which count from its start. */
static HRESULT write_index(mixer *self, IStream *file, input *from)
{
	const DWORD id = chunk_id(from);
	DWORD count = 0, at = 8;
	for (DWORD index = 0; index < self->used; ++index)
		count += self->index[index].id == id;
	if (!count)
		return S_OK;
	const DWORD size = (at + count * 2) * sizeof(DWORD);
	DWORD *const words = LocalAlloc(LPTR, size);
	if (!words)
		return E_OUTOFMEMORY;
	words[0] = MAKELONG(aviTWOCC('i', 'x'), LOWORD(id));
	words[1] = size - 8;
	words[2] = 2 | INDEX_OF_CHUNKS << 24;
	words[3] = count;
	words[4] = id;
	memcpy(words + 5, &self->riff, sizeof self->riff);
	for (DWORD index = 0; index < self->used; ++index)
		if (self->index[index].id == id) {
			words[at++] = (DWORD)(self->index[index].at + 8 - self->riff);
			words[at++] = self->index[index].size | (self->index[index].flags & KEY_FRAME ? 0 : NOT_KEY);
		}
	const HRESULT status = put(self, file, self->position, words, size);
	LocalFree(words);
	if (status != S_OK)
		return status;
	from->indexes[from->index_count].offset = self->position;
	from->indexes[from->index_count].size = size;
	from->indexes[from->index_count++].duration = video_of(from) ? from->chunks - from->chunks_before :
		(DWORD)((from->bytes - from->bytes_before) / max(((const WAVEFORMATEX *)from->pin.type.pbFormat)->nBlockAlign, 1));
	self->position += size;
	return S_OK;
}

/* The older index counts from the word that names the list. */
static HRESULT write_old_index(mixer *self, IStream *file)
{
	const DWORD size = self->used * sizeof(old_entry), head[2] = {ckidAVINEWINDEX, size};
	old_entry *const entries = LocalAlloc(LPTR, size + 1);
	if (!entries)
		return E_OUTOFMEMORY;
	for (DWORD index = 0; index < self->used; ++index) {
		const index_entry *const from = &self->index[index];
		entries[index] = (old_entry){from->id, from->flags, (DWORD)(from->at - self->header + 4), from->size};
	}
	HRESULT status = put(self, file, self->position, head, sizeof head);
	if (status == S_OK)
		status = put(self, file, self->position + sizeof head, entries, size);
	LocalFree(entries);
	self->position += sizeof head + size;
	return status;
}

/* The start of a RIFF after the first one, empty until it ends. */
static HRESULT write_riff_head(mixer *self, IStream *file, ULONGLONG end)
{
	const DWORD size = (DWORD)(end - self->riff);
	const DWORD head[RIFF_HEAD / 4] = {FOURCC_RIFF, size - 8, mmioFOURCC('A', 'V', 'I', 'X'), FOURCC_LIST, size - 20, listtypeAVIMOVIE};
	return put(self, file, self->riff, head, sizeof head);
}

static HRESULT close_riff(mixer *self, IStream *file)
{
	HRESULT status = S_OK;
	for (ULONG index = 0; status == S_OK && index < inputs(self); ++index)
		if (input_at(self, index)->number >= 0)
			status = write_index(self, file, input_at(self, index));
	if (status != S_OK)
		return status;
	if (self->riffs++)
		status = write_riff_head(self, file, self->position);
	else {
		self->first_list_end = self->position;
		if (self->old_wanted)
			status = write_old_index(self, file);
		self->first_end = self->position;
	}
	for (ULONG index = 0; index < inputs(self); ++index) {
		input *const from = input_at(self, index);
		from->chunks_before = from->chunks;
		from->bytes_before = from->bytes;
		if (self->riffs == 1)
			from->first_chunks = from->chunks;
	}
	self->used = 0;
	return status;
}

/* Whether a chunk of this size still fits with the indexes after it: an entry in each of them and their heads. */
static BOOL has_room(const mixer *self, DWORD size)
{
	const ULONGLONG after = (self->used + 1ull) * (sizeof(old_entry) + 2 * sizeof(DWORD)) + (inputs(self) + 1) * 32;
	return self->position + size + 9 + after - self->riff <= (self->riffs ? NEXT_RIFF : FIRST_RIFF);
}

static HRESULT write_chunk(mixer *self, input *from, const BYTE *bytes, DWORD size, BOOL key)
{
	const DWORD head[2] = {chunk_id(from), size};
	HRESULT status;
	if (self->used && !has_room(self, size)) {
		if (self->riffs + 1 == MOST_RIFFS)
			return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
		if ((status = close_riff(self, NULL)) != S_OK)
			return status;
		self->riff = self->position;
		self->position += RIFF_HEAD;
		if ((status = write_riff_head(self, NULL, self->position)) != S_OK)
			return status;
	}
	if (!keep_index(self, (index_entry){self->position, head[0], key ? KEY_FRAME : 0, size}))
		return E_OUTOFMEMORY;
	if ((status = emit(self, self->position, head, sizeof head)) != S_OK || (status = emit(self, self->position + sizeof head, bytes, size)) != S_OK ||
		((size & 1) && (status = emit(self, self->position + sizeof head + size, "", 1)) != S_OK)) {
		--self->used;
		return status;
	}
	self->position += sizeof head + size + (size & 1);
	++from->chunks;
	from->bytes += size;
	from->largest = max(from->largest, size);
	return S_OK;
}

/* Nothing is in the file yet but the header, whose size is known from here on. */
static void start_file(mixer *self)
{
	self->old_wanted = self->old_index;
	measure_header(self);
	self->position = self->first_end = self->first_list_end = self->header;
}

static HRESULT begin(mixer *self)
{
	if (self->begun)
		return S_OK;
	start_file(self);
	const HRESULT status = write_header(self, NULL);
	self->begun = status == S_OK;
	return status;
}

static HRESULT finish(mixer *self, IStream *file)
{
	if (self->done)
		return S_OK;
	self->done = TRUE;
	if (!self->begun)
		start_file(self);
	const HRESULT status = close_riff(self, file);
	return status == S_OK ? write_header(self, file) : status;
}

/* ---- the inputs ---- */

static BOOL input_accepts(pin *self, const AM_MEDIA_TYPE *type)
{
	(void)self;
	if (same(&type->majortype, &MEDIATYPE_Video))
		return same(&type->formattype, &FORMAT_VideoInfo) && type->cbFormat >= offsetof(VIDEOINFOHEADER, bmiHeader) + sizeof(BITMAPINFOHEADER);
	return same(&type->majortype, &MEDIATYPE_Audio) && same(&type->formattype, &FORMAT_WaveFormatEx) && type->cbFormat >= sizeof(PCMWAVEFORMAT);
}

/* Frames that never came are empty ones, so the others keep their times. */
static HRESULT fill(mixer *self, input *from, REFERENCE_TIME start)
{
	const REFERENCE_TIME frame = frame_time(video_of(from));
	const LONGLONG number = (start + frame / 2) / frame;
	HRESULT status = S_OK;
	while (status == S_OK && from->chunks < number)
		status = write_chunk(self, from, NULL, 0, FALSE);
	return status;
}

static HRESULT input_receive(pin *self, IMediaSample *sample)
{
	mixer *const mine = (mixer *)self->owner;
	input *const from = (input *)self;
	const LONG size = IMediaSample_GetActualDataLength(sample);
	const VIDEOINFOHEADER *const video = video_of(from);
	REFERENCE_TIME start = 0, stop;
	BYTE *bytes;
	HRESULT status = IMediaSample_GetPointer(sample, &bytes);
	if (FAILED(status))
		return status;
	const BOOL timed = SUCCEEDED(IMediaSample_GetTime(sample, &start, &stop)) && start > 0;
	EnterCriticalSection(&mine->lock);
	status = mine->done || from->number < 0 ? S_FALSE : begin(mine);
	if (status == S_OK && timed && video)
		status = fill(mine, from, start);
	else if (status == S_OK && timed && !from->chunks) {
		const WAVEFORMATEX *const wave = (const WAVEFORMATEX *)self->type.pbFormat;
		from->start = (DWORD)(start * wave->nAvgBytesPerSec / 10000000 / max(wave->nBlockAlign, 1));
	}
	if (status == S_OK)
		status = write_chunk(mine, from, bytes, size, !video || IMediaSample_IsSyncPoint(sample) == S_OK);
	LeaveCriticalSection(&mine->lock);
	if (FAILED(status) && mine->filter.state != State_Stopped)
		tell_graph(self->owner, EC_ERRORABORT, status, 0);
	return status;
}

/* The file is complete once every stream is. */
static HRESULT input_ended(pin *self)
{
	mixer *const mine = (mixer *)self->owner;
	BOOL last = TRUE;
	EnterCriticalSection(&mine->lock);
	self->ended = TRUE;
	for (ULONG index = 0; index < inputs(mine); ++index)
		last = last && (input_at(mine, index)->number < 0 || input_at(mine, index)->pin.ended);
	const HRESULT status = !last || mine->done ? S_FALSE : begin(mine) == S_OK ? finish(mine, NULL) : E_FAIL;
	LeaveCriticalSection(&mine->lock);
	if (last)
		deliver_end(mine->filter.pins[0]);
	return FAILED(status) ? status : S_OK;
}

static HRESULT add_input(mixer *self);
static HRESULT input_joined(pin *self)
{
	mixer *const mine = (mixer *)self->owner;
	for (ULONG index = 0; index < inputs(mine); ++index)
		if (!input_at(mine, index)->pin.peer)
			return S_OK;
	return inputs(mine) < MOST_INPUTS ? add_input(mine) : S_OK;
}

static const pin_class input_class = {.accepts = input_accepts, .joined = input_joined, .receive = input_receive, .ended = input_ended};

static HRESULT add_input(mixer *self)
{
	WCHAR name[16];
	wsprintfW(name, L"Input %02lu", inputs(self) + 1);
	input *const made = (input *)add_pin(&self->filter, sizeof *made, PINDIR_INPUT, name, &input_class);
	if (made)
		made->number = -1;
	return made ? S_OK : E_OUTOFMEMORY;
}

/* ---- the output ---- */

static HRESULT output_offer(pin *self, ULONG index, AM_MEDIA_TYPE *out)
{
	(void)self;
	if (index)
		return VFW_S_NO_MORE_ITEMS;
	*out = (AM_MEDIA_TYPE){.majortype = MEDIATYPE_Stream, .subtype = MEDIASUBTYPE_Avi, .bFixedSizeSamples = TRUE, .lSampleSize = 512};
	return S_OK;
}
static BOOL output_accepts(pin *self, const AM_MEDIA_TYPE *type) { return (void)self, same(&type->majortype, &MEDIATYPE_Stream) && same(&type->subtype, &MEDIASUBTYPE_Avi); }
static void output_buffers(pin *self, ALLOCATOR_PROPERTIES *wanted)
{
	(void)self;
	wanted->cbBuffer = max(wanted->cbBuffer, PART_BYTES);
	wanted->cBuffers = max(wanted->cBuffers, 4);
}
static HRESULT output_query(pin *self, REFIID iid, void **out)
{
	return same(iid, &IID_IMediaSeeking) || same(iid, &IID_IMediaPosition) ? IUnknown_QueryInterface(((mixer *)self->owner)->seeking, iid, out) : E_NOINTERFACE;
}
static const pin_class output_class = {.accepts = output_accepts, .offer = output_offer, .buffers = output_buffers, .query = output_query};

/* ---- the filter ---- */

static HRESULT mixer_pause(filter *self)
{
	mixer *const mine = (mixer *)self;
	int number = 0;
	mine->begun = mine->done = FALSE;
	mine->position = mine->riff = 0;
	mine->used = mine->riffs = 0;
	for (ULONG index = 0; index < inputs(mine); ++index) {
		input *const from = input_at(mine, index);
		from->number = from->pin.peer ? number++ : -1;
		from->chunks = from->largest = from->start = 0;
		from->index_count = from->chunks_before = from->first_chunks = 0;
		from->bytes = from->bytes_before = 0;
		from->pin.ended = FALSE;
		if (from->number >= 0 && !from->indexes && !(from->indexes = HeapAlloc(GetProcessHeap(), 0, MOST_RIFFS * sizeof *from->indexes)))
			return E_OUTOFMEMORY;
	}
	return !number || !self->pins[0]->allocator ? S_OK : IMemAllocator_Commit(self->pins[0]->allocator);
}

static HRESULT mixer_stop(filter *self)
{
	mixer *const mine = (mixer *)self;
	pin *const out = self->pins[0];
	IStream *file = NULL;
	if (out->allocator)
		IMemAllocator_Decommit(out->allocator);
	EnterCriticalSection(&mine->lock);
	if (mine->begun && !mine->done && out->peer && SUCCEEDED(IPin_QueryInterface(out->peer, &IID_IStream, (void **)&file))) {
		finish(mine, file);
		IStream_Release(file);
	}
	mine->done = TRUE;
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}

static HRESULT mixer_query(filter *self, REFIID iid, void **out)
{
	mixer *const mine = (mixer *)self;
	if (same(iid, &IID_IMediaSeeking) || same(iid, &IID_IMediaPosition))
		return IUnknown_QueryInterface(mine->seeking, iid, out);
	*out = same(iid, &IID_IConfigAviMux) ? (void *)&mine->config : same(iid, &IID_IConfigInterleaving) ? (void *)&mine->interleaving : NULL;
	return *out ? reference_filter(self), S_OK : E_NOINTERFACE;
}

static void mixer_destroy(filter *self)
{
	mixer *const mine = (mixer *)self;
	if (mine->seeking)
		IUnknown_Release(mine->seeking);
	for (ULONG index = 0; index < inputs(mine); ++index)
		if (input_at(mine, index)->indexes)
			HeapFree(GetProcessHeap(), 0, input_at(mine, index)->indexes);
	if (mine->index)
		HeapFree(GetProcessHeap(), 0, mine->index);
	DeleteCriticalSection(&mine->lock);
}

static const filter_class mixer_class = {.pause = mixer_pause, .stop = mixer_stop, .query = mixer_query, .destroy = mixer_destroy};

HRESULT new_mixer(REFCLSID identity, IUnknown *outer, REFIID iid, void **out)
{
	mixer *const made = (mixer *)make_filter(sizeof *made, identity, outer, &mixer_class);
	if (!made)
		return E_OUTOFMEMORY;
	made->config.lpVtbl = &config_table;
	made->interleaving.lpVtbl = &interleaving_table;
	made->master = -1;
	made->old_index = TRUE;
	made->every = 10000000;
	InitializeCriticalSection(&made->lock);
	if (add_pin(&made->filter, sizeof(pin), PINDIR_OUTPUT, L"AVI Out", &output_class) && SUCCEEDED(add_input(made)))
		make_pass_through((IUnknown *)&made->filter.face, &input_at(made, 0)->pin.face, &made->seeking);
	return hand_over(&made->filter, iid, out);
}
