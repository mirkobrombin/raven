/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* mfreadwrite.dll's sink writer: a media file made from the samples a program hands over. The host encodes them and puts the file
 * together, and the bytes it makes are written where they belong whenever the program comes by. */
#include "../raven-media/mfformats.h"
#include <cguid.h>
#include <mfreadwrite.h>

#define EXPORT __declspec(dllexport)

typedef struct {
	/* What the file keeps and what the program gives; the latter is the former until the program says otherwise. */
	RavenMediaTrack track;
	/* The lines of the program's pictures start with the last one. */
	BOOL upside_down;
	MF_SINK_WRITER_STATISTICS seen;
} writer_stream;

typedef struct {
	IMFSinkWriterEx face;
	LONG references;
	CRITICAL_SECTION lock;
	DWORD file;
	IMFByteStream *bytes;
	/* Opened here and closed here. */
	BOOL own;
	HANDLE media, news;
	IMFSinkWriterCallback *callback;
	DWORD count;
	writer_stream *streams;
	BOOL finished, any_sample;
	HRESULT failed;
	/* Where the byte stream stands, as far as the writer moved it. */
	UINT64 place;
} writer;

/* ---- the file ---- */

static HRESULT store(writer *self, UINT64 place, const BYTE *bytes, DWORD size)
{
	HRESULT status = S_OK;
	if (place != self->place)
		status = IMFByteStream_SetCurrentPosition(self->bytes, place);
	while (SUCCEEDED(status) && size) {
		ULONG written = 0;
		if (SUCCEEDED(status = IMFByteStream_Write(self->bytes, bytes, size, &written)) && !written)
			status = E_FAIL;
		bytes += written;
		size -= written;
		place += written;
	}
	self->place = place;
	return status;
}

/* Writes what the host has made. S_FALSE when the file is whole. */
static HRESULT write_made(writer *self)
{
	while (SUCCEEDED(self->failed)) {
		RavenMediaRange range;
		BYTE *bytes;
		const DWORD state = RavenMediaMade(self->media, &range, NULL, 0);
		if (state == RAVEN_MEDIA_WAITING)
			return S_OK;
		if (state == RAVEN_MEDIA_ENDED)
			return S_FALSE;
		if (state != RAVEN_MEDIA_READY)
			self->failed = E_FAIL;
		else if (!(bytes = LocalAlloc(LMEM_FIXED, range.length)))
			self->failed = E_OUTOFMEMORY;
		else {
			RavenMediaMade(self->media, &range, bytes, range.length);
			self->failed = store(self, range.offset, bytes, range.length);
			LocalFree(bytes);
		}
	}
	return self->failed;
}

/* ---- the object ---- */

static HRESULT WINAPI writer_query(IMFSinkWriterEx *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFSinkWriter) || guid_equal(iid, &IID_IMFSinkWriterEx) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFSinkWriterEx_AddRef(self);
	return S_OK;
}

static ULONG WINAPI writer_reference(IMFSinkWriterEx *self) { return (ULONG)InterlockedIncrement(&((writer *)self)->references); }

static void free_writer(writer *self)
{
	if (self->media)
		RavenMediaClose(self->media);
	if (self->news)
		CloseHandle(self->news);
	if (self->callback)
		IMFSinkWriterCallback_Release(self->callback);
	if (self->bytes) {
		if (self->own)
			IMFByteStream_Close(self->bytes);
		IMFByteStream_Release(self->bytes);
	}
	LocalFree(self->streams);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
}

static ULONG WINAPI writer_release(IMFSinkWriterEx *self)
{
	const LONG left = InterlockedDecrement(&((writer *)self)->references);
	if (!left)
		free_writer((writer *)self);
	return (ULONG)left;
}

/* ---- the streams ---- */

static HRESULT WINAPI writer_add(IMFSinkWriterEx *face, IMFMediaType *type, DWORD *index)
{
	writer *const self = (writer *)face;
	RavenMediaStreamAbout about;
	writer_stream *streams;
	HRESULT status = S_OK;
	if (!type || !index)
		return E_INVALIDARG;
	if (!about_type(type, &about))
		return MF_E_INVALIDMEDIATYPE;
	EnterCriticalSection(&self->lock);
	if (self->media)
		status = MF_E_INVALIDREQUEST;
	else if (!(streams = LocalAlloc(LPTR, (self->count + 1) * sizeof *streams)))
		status = E_OUTOFMEMORY;
	else {
		if (self->count)
			memcpy(streams, self->streams, self->count * sizeof *streams);
		streams[self->count].track.given = streams[self->count].track.kept = about;
		streams[self->count].seen.cb = sizeof streams->seen;
		LocalFree(self->streams);
		self->streams = streams;
		*index = self->count++;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* Pictures in RGB start with the last line, unless the type gives a stride that says otherwise. */
static BOOL starts_last(IMFMediaType *type, const RavenMediaStreamAbout *about)
{
	UINT32 stride;
	if (!about->video || about->format < RAVEN_MEDIA_BGRX || about->format > RAVEN_MEDIA_BGR16)
		return FALSE;
	return FAILED(IMFMediaType_GetUINT32(type, &MF_MT_DEFAULT_STRIDE, &stride)) || (LONG)stride < 0;
}

static HRESULT WINAPI writer_input(IMFSinkWriterEx *face, DWORD index, IMFMediaType *type, IMFAttributes *parameters)
{
	writer *const self = (writer *)face;
	RavenMediaStreamAbout about;
	HRESULT status = S_OK;
	if (!type)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (index >= self->count)
		status = MF_E_INVALIDSTREAMNUMBER;
	else if (self->media)
		status = MF_E_INVALIDREQUEST;
	else if (!about_type(type, &about) || !about.video != !self->streams[index].track.kept.video ||
		(about.format >= RAVEN_MEDIA_H264 && about.format != self->streams[index].track.kept.format) ||
		(about.video && about.format < RAVEN_MEDIA_H264 && (!about.width || !about.height)))
		status = MF_E_INVALIDMEDIATYPE;
	else {
		self->streams[index].track.given = about;
		self->streams[index].upside_down = starts_last(type, &about);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI writer_begin(IMFSinkWriterEx *face)
{
	writer *const self = (writer *)face;
	RavenMediaTrack *tracks;
	HRESULT status = S_OK;
	DWORD index;
	EnterCriticalSection(&self->lock);
	if (self->media || !self->count)
		status = MF_E_INVALIDREQUEST;
	else if (!(tracks = LocalAlloc(LMEM_FIXED, self->count * sizeof *tracks)))
		status = E_OUTOFMEMORY;
	else {
		for (index = 0; index < self->count; ++index)
			tracks[index] = self->streams[index].track;
		if (!(self->media = RavenMediaMake(self->file, tracks, self->count, self->news)))
			status = MF_E_TOPO_CODEC_NOT_FOUND;
		LocalFree(tracks);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- the samples ---- */

static UINT32 line_size(const RavenMediaStreamAbout *about)
{
	const UINT32 bytes = about->format == RAVEN_MEDIA_BGR ? 3 : about->format == RAVEN_MEDIA_BGR16 ? 2 : 4;
	return (about->width * bytes + 3) & ~3u;
}

static BYTE *turned(const BYTE *bytes, UINT32 line, UINT32 height)
{
	BYTE *const lines = LocalAlloc(LMEM_FIXED, (SIZE_T)line * height);
	UINT32 at;
	for (at = 0; lines && at < height; ++at)
		memcpy(lines + (SIZE_T)at * line, bytes + (SIZE_T)(height - 1 - at) * line, line);
	return lines;
}

/* Hands a sample to the encoder, once it has room. The file grows meanwhile. */
static HRESULT put(writer *self, DWORD index, const RavenMediaSampleAbout *about, const BYTE *bytes)
{
	for (;;) {
		const DWORD state = RavenMediaPut(self->media, index, about, bytes);
		const HRESULT status = write_made(self);
		if (state == RAVEN_MEDIA_READY || FAILED(status))
			return FAILED(status) ? status : S_OK;
		if (state != RAVEN_MEDIA_WAITING)
			return self->failed = E_FAIL;
		WaitForSingleObject(self->news, INFINITE);
	}
}

static HRESULT put_buffer(writer *self, DWORD index, IMFMediaBuffer *buffer, RavenMediaSampleAbout *about)
{
	writer_stream *const stream = &self->streams[index];
	const RavenMediaStreamAbout *const given = &stream->track.given;
	const UINT32 line = stream->upside_down ? line_size(given) : 0;
	BYTE *bytes, *lines = NULL;
	DWORD size;
	HRESULT status = IMFMediaBuffer_Lock(buffer, &bytes, NULL, &size);
	if (FAILED(status))
		return status;
	about->size = size;
	if (line && size / line < given->height)
		status = MF_E_BUFFERTOOSMALL;
	else if (line && !(lines = turned(bytes, line, given->height)))
		status = E_OUTOFMEMORY;
	else {
		if (line)
			about->size = line * given->height;
		status = put(self, index, about, lines ? lines : bytes);
	}
	LocalFree(lines);
	IMFMediaBuffer_Unlock(buffer);
	return status;
}

static HRESULT ready_for(const writer *self, DWORD index)
{
	return !self->media || self->finished ? MF_E_INVALIDREQUEST : index >= self->count ? MF_E_INVALIDSTREAMNUMBER : self->failed;
}

static HRESULT WINAPI writer_write(IMFSinkWriterEx *face, DWORD index, IMFSample *sample)
{
	writer *const self = (writer *)face;
	RavenMediaSampleAbout about = {-1, -1, 0, TRUE, FALSE, 0};
	IMFMediaBuffer *buffer;
	LONGLONG time;
	UINT32 flag;
	HRESULT status;
	if (!sample)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (SUCCEEDED(status = ready_for(self, index)) && SUCCEEDED(status = IMFSample_GetSampleTime(sample, &time)) &&
		SUCCEEDED(status = IMFSample_ConvertToContiguousBuffer(sample, &buffer))) {
		about.time = time;
		if (SUCCEEDED(IMFSample_GetSampleDuration(sample, &time)))
			about.duration = time;
		if (SUCCEEDED(IMFSample_GetUINT32(sample, &MFSampleExtension_Discontinuity, &flag)))
			about.gap = flag != 0;
		if (SUCCEEDED(status = put_buffer(self, index, buffer, &about))) {
			MF_SINK_WRITER_STATISTICS *const seen = &self->streams[index].seen;
			seen->llLastTimestampReceived = seen->llLastTimestampEncoded = seen->llLastTimestampProcessed = about.time;
			++seen->qwNumSamplesReceived;
			++seen->qwNumSamplesEncoded;
			++seen->qwNumSamplesProcessed;
			seen->qwByteCountProcessed += about.size;
			self->any_sample = TRUE;
		}
		IMFMediaBuffer_Release(buffer);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI writer_tick(IMFSinkWriterEx *face, DWORD index, LONGLONG time)
{
	writer *const self = (writer *)face;
	HRESULT status;
	EnterCriticalSection(&self->lock);
	if (SUCCEEDED(status = ready_for(self, index))) {
		/* The samples say when they are, so the file has the gap too. */
		self->streams[index].seen.llLastStreamTickReceived = time;
		++self->streams[index].seen.qwNumStreamTicksReceived;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* What came before is with the encoder already. */
static HRESULT WINAPI writer_mark(IMFSinkWriterEx *face, DWORD index, void *context)
{
	writer *const self = (writer *)face;
	HRESULT status;
	EnterCriticalSection(&self->lock);
	status = self->callback ? ready_for(self, index) : MF_E_INVALIDREQUEST;
	LeaveCriticalSection(&self->lock);
	return SUCCEEDED(status) ? IMFSinkWriterCallback_OnMarker(self->callback, index, context) : status;
}

/* A segment ends or samples are to be dropped: nothing waits here, so only the request is checked. */
static HRESULT for_streams(writer *self, DWORD index)
{
	HRESULT status;
	EnterCriticalSection(&self->lock);
	status = ready_for(self, index == (DWORD)MF_SINK_WRITER_ALL_STREAMS ? 0 : index);
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI writer_segment(IMFSinkWriterEx *self, DWORD index) { return for_streams((writer *)self, index); }
static HRESULT WINAPI writer_flush(IMFSinkWriterEx *self, DWORD index) { return for_streams((writer *)self, index); }

/* ---- the end ---- */

static HRESULT finish(writer *self)
{
	HRESULT status;
	EnterCriticalSection(&self->lock);
	while ((status = write_made(self)) == S_OK)
		WaitForSingleObject(self->news, INFINITE);
	if (status == S_FALSE)
		status = IMFByteStream_Flush(self->bytes);
	RavenMediaClose(self->media);
	self->media = NULL;
	if (self->own) {
		IMFByteStream_Close(self->bytes);
		self->own = FALSE;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static DWORD WINAPI finish_later(void *argument)
{
	writer *const self = argument;
	IMFSinkWriterCallback_OnFinalize(self->callback, finish(self));
	writer_release(&self->face);
	return 0;
}

static HRESULT WINAPI writer_finalize(IMFSinkWriterEx *face)
{
	writer *const self = (writer *)face;
	HRESULT status;
	DWORD index;
	EnterCriticalSection(&self->lock);
	if (SUCCEEDED(status = ready_for(self, 0))) {
		self->finished = TRUE;
		if (self->any_sample)
			for (index = 0; index < self->count; ++index)
				RavenMediaEnd(self->media, index);
		else
			status = MF_E_SINK_NO_SAMPLES_PROCESSED;
	}
	LeaveCriticalSection(&self->lock);
	if (FAILED(status) || !self->callback)
		return FAILED(status) ? status : finish(self);
	writer_reference(face);
	if (QueueUserWorkItem(finish_later, self, WT_EXECUTELONGFUNCTION))
		return S_OK;
	writer_release(face);
	return HRESULT_FROM_WIN32(GetLastError());
}

/* ---- questions ---- */

static HRESULT WINAPI writer_service(IMFSinkWriterEx *face, DWORD index, REFGUID service, REFIID iid, LPVOID *out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	/* The host encodes and writes, so no encoder and no sink can be reached here. */
	return index != (DWORD)MF_SINK_WRITER_MEDIASINK && index >= ((writer *)face)->count ? MF_E_INVALIDSTREAMNUMBER : MF_E_UNSUPPORTED_SERVICE;
}

static HRESULT WINAPI writer_statistics(IMFSinkWriterEx *face, DWORD index, MF_SINK_WRITER_STATISTICS *out)
{
	writer *const self = (writer *)face;
	HRESULT status = S_OK;
	DWORD at;
	if (!out || out->cb != sizeof *out)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (index < self->count)
		*out = self->streams[index].seen;
	else if (index != (DWORD)MF_SINK_WRITER_ALL_STREAMS)
		status = MF_E_INVALIDSTREAMNUMBER;
	else {
		memset(out, 0, sizeof *out);
		out->cb = sizeof *out;
		for (at = 0; at < self->count; ++at) {
			const MF_SINK_WRITER_STATISTICS *const seen = &self->streams[at].seen;
			out->qwNumSamplesReceived += seen->qwNumSamplesReceived;
			out->qwNumSamplesEncoded += seen->qwNumSamplesEncoded;
			out->qwNumSamplesProcessed += seen->qwNumSamplesProcessed;
			out->qwNumStreamTicksReceived += seen->qwNumStreamTicksReceived;
			out->qwByteCountProcessed += seen->qwByteCountProcessed;
		}
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI writer_transform(IMFSinkWriterEx *self, DWORD stream, DWORD index, GUID *category, IMFTransform **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return stream >= ((writer *)self)->count ? MF_E_INVALIDSTREAMNUMBER : MF_E_INVALIDINDEX;
}

static IMFSinkWriterExVtbl writer_table = {
	writer_query, writer_reference, writer_release, writer_add, writer_input, writer_begin, writer_write, writer_tick, writer_mark, writer_segment,
	writer_flush, writer_finalize, writer_service, writer_statistics, writer_transform
};

/* ---- making one ---- */

static DWORD file_of_name(const WCHAR *address)
{
	static const struct {
		const WCHAR *ending;
		DWORD file;
	} files[] = {{L".mp4", RAVEN_MEDIA_FILE_MP4}, {L".m4v", RAVEN_MEDIA_FILE_MP4}, {L".m4a", RAVEN_MEDIA_FILE_MP4}, {L".3gp", RAVEN_MEDIA_FILE_3GP},
		{L".3g2", RAVEN_MEDIA_FILE_3GP}, {L".wmv", RAVEN_MEDIA_FILE_ASF}, {L".wma", RAVEN_MEDIA_FILE_ASF}, {L".asf", RAVEN_MEDIA_FILE_ASF},
		{L".avi", RAVEN_MEDIA_FILE_AVI}, {L".wav", RAVEN_MEDIA_FILE_WAVE}, {L".mp3", RAVEN_MEDIA_FILE_MP3}, {L".aac", RAVEN_MEDIA_FILE_ADTS},
		{L".adts", RAVEN_MEDIA_FILE_ADTS}, {L".ac3", RAVEN_MEDIA_FILE_AC3}};
	const int length = lstrlenW(address);
	DWORD index;
	for (index = 0; index < ARRAYSIZE(files); ++index) {
		const int ending = lstrlenW(files[index].ending);
		if (length > ending && !lstrcmpiW(address + length - ending, files[index].ending))
			return files[index].file;
	}
	return 0;
}

static DWORD file_of_type(IMFAttributes *attributes)
{
	static const struct {
		const GUID *type;
		DWORD file;
	} files[] = {{&MFTranscodeContainerType_MPEG4, RAVEN_MEDIA_FILE_MP4}, {&MFTranscodeContainerType_FMPEG4, RAVEN_MEDIA_FILE_FRAGMENTED_MP4},
		{&MFTranscodeContainerType_3GP, RAVEN_MEDIA_FILE_3GP}, {&MFTranscodeContainerType_ASF, RAVEN_MEDIA_FILE_ASF},
		{&MFTranscodeContainerType_AVI, RAVEN_MEDIA_FILE_AVI}, {&MFTranscodeContainerType_WAVE, RAVEN_MEDIA_FILE_WAVE},
		{&MFTranscodeContainerType_MP3, RAVEN_MEDIA_FILE_MP3}, {&MFTranscodeContainerType_ADTS, RAVEN_MEDIA_FILE_ADTS},
		{&MFTranscodeContainerType_AC3, RAVEN_MEDIA_FILE_AC3}};
	DWORD index;
	GUID type;
	if (attributes && SUCCEEDED(IMFAttributes_GetGUID(attributes, &MF_TRANSCODE_CONTAINERTYPE, &type)))
		for (index = 0; index < ARRAYSIZE(files); ++index)
			if (guid_equal(&type, files[index].type))
				return files[index].file;
	return 0;
}

EXPORT HRESULT WINAPI MFCreateSinkWriterFromURL(LPCWSTR address, IMFByteStream *bytes, IMFAttributes *attributes, IMFSinkWriter **out)
{
	writer *self;
	HRESULT status = S_OK;
	DWORD file;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!address && !bytes)
		return E_INVALIDARG;
	if (!(file = file_of_type(attributes)) && !(file = address ? file_of_name(address) : 0))
		return address ? MF_E_NOT_FOUND : E_INVALIDARG;
	if (!(self = LocalAlloc(LPTR, sizeof *self)))
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &writer_table;
	self->references = 1;
	self->file = file;
	InitializeCriticalSection(&self->lock);
	if (attributes)
		IMFAttributes_GetUnknown(attributes, &MF_SINK_WRITER_ASYNC_CALLBACK, &IID_IMFSinkWriterCallback, (void **)&self->callback);
	if (!(self->news = CreateEventW(NULL, FALSE, FALSE, NULL)))
		status = E_OUTOFMEMORY;
	else if ((self->bytes = bytes)) {
		IMFByteStream_AddRef(bytes);
		self->place = ~(UINT64)0;
	} else if (SUCCEEDED(status = MFCreateFile(MF_ACCESSMODE_WRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, address, &self->bytes)))
		self->own = TRUE;
	if (FAILED(status)) {
		free_writer(self);
		return status;
	}
	*out = (IMFSinkWriter *)&self->face;
	return S_OK;
}
