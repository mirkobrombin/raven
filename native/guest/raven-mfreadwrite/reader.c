/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* mfreadwrite.dll's source reader: the samples of a media source, one after the other, in the types the program asks for. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include "../raven-media/mfsource.h"

#define EXPORT __declspec(dllexport)

typedef struct reader reader;

/* A sample, or a flag with none, on its way to the program. */
typedef struct delivery {
	struct delivery *next;
	IMFSample *sample;
	LONGLONG time;
	DWORD flags;
	HRESULT status;
} delivery;

/* The listener for the events of a stream, or of the source itself. */
typedef struct {
	IMFAsyncCallback face;
	reader *reader;
	DWORD index;
} listener;

typedef struct {
	listener listener;
	IMFMediaStream *stream;
	IMFStreamDescriptor *descriptor;
	IMFMediaType *type;
	delivery *first, *last;
	/* The samples the program waits for, and those the source was asked for. */
	DWORD wanted, requested;
	/* How often the source was started and has not said so on this stream yet: what it still delivers is from before. */
	DWORD starting;
	/* What comes again from before this time after a start in the middle was delivered already. */
	LONGLONG reached;
	BOOL video, selected, ended, changed, flushed;
} reader_stream;

struct reader {
	IMFSourceReader face;
	LONG references;
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE arrived;
	IMFMediaSource *source;
	IRavenSource *raven;
	IMFPresentationDescriptor *presentation;
	IMFSourceReaderCallback *callback;
	listener listener;
	HRESULT failed;
	DWORD count, next;
	/* The source runs with the streams and types as they are now; it is started again when they change. */
	BOOL runs, begun, closes_source, closed;
	/* The program's functions are called by one thread at a time, in order. */
	BOOL calling, all_flushed;
	/* Where the program last went. */
	LONGLONG position;
	reader_stream streams[];
};

static BOOL same(REFGUID left, REFGUID right) { return !memcmp(left, right, sizeof(GUID)); }

/* ---- deliveries ---- */

static void deliver(reader_stream *stream, IMFSample *sample, LONGLONG time, DWORD flags, HRESULT status)
{
	delivery *const item = LocalAlloc(LPTR, sizeof *item);
	if (!item)
		return;
	if ((item->sample = sample))
		IMFSample_AddRef(sample);
	item->time = time;
	item->flags = flags;
	item->status = status;
	if (stream->last)
		stream->last->next = item;
	else
		stream->first = item;
	stream->last = item;
}

static delivery *take(reader_stream *stream)
{
	delivery *const item = stream->first;
	if (item && !(stream->first = item->next))
		stream->last = NULL;
	return item;
}

static void drop_deliveries(reader_stream *stream)
{
	delivery *item;
	while ((item = take(stream))) {
		if (item->sample)
			IMFSample_Release(item->sample);
		LocalFree(item);
	}
}

/* Asks the source for as many samples as the program waits for. */
static void request(reader_stream *stream)
{
	while (stream->stream && !stream->starting && !stream->ended && stream->requested < stream->wanted) {
		if (FAILED(IMFMediaStream_RequestSample(stream->stream, NULL)))
			return;
		++stream->requested;
	}
}

/* Tells the program of one thing it waits for. The lock is left for its function. */
static BOOL call_back(reader *self)
{
	DWORD index;
	if (self->all_flushed) {
		self->all_flushed = FALSE;
		LeaveCriticalSection(&self->lock);
		IMFSourceReaderCallback_OnFlush(self->callback, (DWORD)MF_SOURCE_READER_ALL_STREAMS);
		EnterCriticalSection(&self->lock);
		return TRUE;
	}
	for (index = 0; index < self->count; ++index) {
		reader_stream *const stream = &self->streams[index];
		delivery *item = NULL;
		if (stream->flushed)
			stream->flushed = FALSE;
		else if (!stream->wanted || !(item = take(stream)))
			continue;
		if (item) {
			--stream->wanted;
			if (item->sample)
				stream->reached = item->time + 1;
		}
		LeaveCriticalSection(&self->lock);
		if (item) {
			IMFSourceReaderCallback_OnReadSample(self->callback, item->status, index, item->flags, item->time, item->sample);
			if (item->sample)
				IMFSample_Release(item->sample);
			LocalFree(item);
		} else {
			IMFSourceReaderCallback_OnFlush(self->callback, index);
		}
		EnterCriticalSection(&self->lock);
		return TRUE;
	}
	return FALSE;
}

/* Has another thread look for what there is to tell. */
static HRESULT tell_later(reader *self) { return IMFMediaSource_QueueEvent(self->source, MEUnknown, &GUID_NULL, S_OK, NULL); }

/* ---- events ---- */

static void stream_event(reader_stream *stream, MediaEventType type, HRESULT status, const PROPVARIANT *value)
{
	IMFSample *sample;
	LONGLONG time = 0;
	DWORD told;
	switch (type) {
	case MEStreamStarted:
	case MEStreamSeeked:
		if (stream->starting && !--stream->starting) {
			stream->requested = 0;
			request(stream);
		}
		break;
	case MEMediaSample:
		if (stream->starting || value->vt != VT_UNKNOWN || FAILED(IUnknown_QueryInterface(value->punkVal, &IID_IMFSample, (void **)&sample)))
			break;
		if (stream->requested)
			--stream->requested;
		if (FAILED(IMFSample_GetSampleTime(sample, &time)) || time >= stream->reached) {
			deliver(stream, sample, time, stream->changed ? MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED : 0, status);
			stream->changed = FALSE;
		} else {
			request(stream);
		}
		IMFSample_Release(sample);
		break;
	case MEEndOfStream:
		if (stream->starting)
			break;
		stream->ended = TRUE;
		stream->requested = 0;
		for (told = 0; !told || told < stream->wanted; ++told)
			deliver(stream, NULL, 0, MF_SOURCE_READERF_ENDOFSTREAM, S_OK);
		break;
	case MEStreamTick:
		if (!stream->starting)
			deliver(stream, NULL, value->vt == VT_I8 ? value->hVal.QuadPart : 0, MF_SOURCE_READERF_STREAMTICK, S_OK);
		break;
	}
}

static void source_event(reader *self, MediaEventType type, HRESULT status, const PROPVARIANT *value)
{
	IMFMediaStream *stream;
	IMFStreamDescriptor *descriptor;
	DWORD index;
	if (type == MEError || FAILED(status)) {
		self->failed = FAILED(status) ? status : E_FAIL;
		for (index = 0; index < self->count; ++index)
			if (self->streams[index].wanted)
				deliver(&self->streams[index], NULL, 0, MF_SOURCE_READERF_ERROR, self->failed);
		return;
	}
	if (type != MENewStream || value->vt != VT_UNKNOWN || FAILED(IUnknown_QueryInterface(value->punkVal, &IID_IMFMediaStream, (void **)&stream)))
		return;
	if (SUCCEEDED(IMFMediaStream_GetStreamDescriptor(stream, &descriptor))) {
		for (index = 0; index < self->count; ++index)
			if (self->streams[index].descriptor == descriptor && !self->streams[index].stream) {
				self->streams[index].stream = stream;
				IMFMediaStream_AddRef(stream);
				IMFMediaStream_BeginGetEvent(stream, &self->streams[index].listener.face, NULL);
			}
		IMFStreamDescriptor_Release(descriptor);
	}
	IMFMediaStream_Release(stream);
}

static HRESULT WINAPI listener_query(IMFAsyncCallback *self, REFIID iid, void **out)
{
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFAsyncCallback) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFAsyncCallback_AddRef(self);
	return S_OK;
}

static void free_reader(reader *self);

/* The listeners keep the reader's memory; the program's references are counted apart, so that its last one can stop the source. */
static ULONG WINAPI listener_reference(IMFAsyncCallback *self) { return (ULONG)InterlockedIncrement(&((listener *)self)->reader->references); }

static ULONG WINAPI listener_release(IMFAsyncCallback *self)
{
	reader *const owner = ((listener *)self)->reader;
	const LONG left = InterlockedDecrement(&owner->references);
	if (!left)
		free_reader(owner);
	return (ULONG)left;
}

static HRESULT WINAPI listener_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }
