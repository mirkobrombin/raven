/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the media source over a file, whose streams the host splits and decodes. */
#include "mfformats.h"
#include "mfsource.h"
#include <cguid.h>

enum { MOST_STREAMS = 32, LONGEST_READ = 256 * 1024 };

typedef struct request {
	struct request *next;
	IUnknown *token;
} request;

typedef struct media_source media_source;

/* A stream lives as long as its source, which counts the references to both. */
typedef struct {
	IMFMediaStream face;
	media_source *source;
	IMFMediaEventQueue *events;
	IMFStreamDescriptor *descriptor;
	RavenMediaStreamAbout about;
	RavenMediaChoice choice;
	request *first, *last;
	BOOL selected, announced, ended;
} source_stream;

struct media_source {
	IMFMediaSource face;
	IRavenSource raven;
	LONG references;
	/* Guards everything below but the byte stream, which only the thread that feeds the host uses. */
	CRITICAL_SECTION lock;
	IMFMediaEventQueue *events;
	IMFByteStream *bytes;
	HANDLE media, news, thread;
	INT64 duration;
	DWORD count;
	source_stream streams[MOST_STREAMS];
	enum { STOPPED, STARTED, PAUSED, SHUT } state;
	BOOL presented;
	volatile LONG leaving;
	BYTE *buffer;
};

static media_source *source_of_raven(IRavenSource *self) { return CONTAINING_RECORD(self, media_source, raven); }

/* ---- feeding the host ---- */

/* Hands over the part of the file the host waits for, if it waits for one. */
static BOOL feed(media_source *source)
{
	RavenMediaRange range;
	ULONG done = 0;
	if (!RavenMediaWanted(source->media, &range))
		return FALSE;
	if (range.length > LONGEST_READ)
		range.length = LONGEST_READ;
	if (range.length && (FAILED(IMFByteStream_SetCurrentPosition(source->bytes, range.offset)) ||
		FAILED(IMFByteStream_Read(source->bytes, source->buffer, range.length, &done))))
		done = 0;
	range.length = done;
	return RavenMediaFeed(source->media, &range, source->buffer);
}

static HRESULT make_sample(const RavenMediaSampleAbout *about, IMFSample **out)
{
	IMFMediaBuffer *buffer;
	HRESULT status = MFCreateMemoryBuffer(about->size ? about->size : 1, &buffer);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = MFCreateSample(out))) {
		IMFMediaBuffer_SetCurrentLength(buffer, about->size);
		IMFSample_AddBuffer(*out, buffer);
		if (about->time >= 0)
			IMFSample_SetSampleTime(*out, about->time);
		if (about->duration >= 0)
			IMFSample_SetSampleDuration(*out, about->duration);
		IMFSample_SetUINT32(*out, &MFSampleExtension_CleanPoint, about->key != 0);
		if (about->gap)
			IMFSample_SetUINT32(*out, &MFSampleExtension_Discontinuity, TRUE);
	}
	IMFMediaBuffer_Release(buffer);
	return status;
}

/* The next sample of a stream, or none with S_FALSE while the host has none ready and with MF_E_END_OF_STREAM after the last. */
static HRESULT take_sample(media_source *source, DWORD index, IMFSample **out)
{
	RavenMediaSampleAbout about;
	IMFMediaBuffer *buffer;
	BYTE *bytes;
	HRESULT status;
	*out = NULL;
	switch (RavenMediaTake(source->media, index, &about, NULL, 0)) {
	case RAVEN_MEDIA_WAITING:
		return S_FALSE;
	case RAVEN_MEDIA_ENDED:
		return MF_E_END_OF_STREAM;
	case RAVEN_MEDIA_FAILED:
		return MF_E_INVALID_FORMAT;
	}
	if (FAILED(status = make_sample(&about, out)))
		return status;
	if (SUCCEEDED(status = IMFSample_GetBufferByIndex(*out, 0, &buffer))) {
		if (SUCCEEDED(status = IMFMediaBuffer_Lock(buffer, &bytes, NULL, NULL))) {
			RavenMediaTake(source->media, index, &about, bytes, about.size ? about.size : 1);
			IMFMediaBuffer_Unlock(buffer);
		}
		IMFMediaBuffer_Release(buffer);
	}
	return status;
}

static void forget_requests(source_stream *stream)
{
	while (stream->first) {
		request *const item = stream->first;
		stream->first = item->next;
		if (item->token)
			IUnknown_Release(item->token);
		LocalFree(item);
	}
	stream->last = NULL;
}

/* Answers the first request of a stream; FALSE when it has to wait. */
static BOOL answer(media_source *source, DWORD index)
{
	source_stream *stream = &source->streams[index];
	request *const item = stream->first;
	IMFSample *sample;
	const HRESULT status = take_sample(source, index, &sample);
	if (status == S_FALSE)
		return FALSE;
	if (status == MF_E_END_OF_STREAM) {
		stream->ended = TRUE;
		forget_requests(stream);
		IMFMediaEventQueue_QueueEventParamVar(stream->events, MEEndOfStream, &GUID_NULL, S_OK, NULL);
		return FALSE;
	}
	if (FAILED(status)) {
		forget_requests(stream);
		IMFMediaEventQueue_QueueEventParamVar(source->events, MEError, &GUID_NULL, status, NULL);
		if (sample)
			IMFSample_Release(sample);
		return FALSE;
	}
	if (item->token)
		IMFSample_SetUnknown(sample, &MFSampleExtension_Token, item->token);
	IMFMediaEventQueue_QueueEventParamUnk(stream->events, MEMediaSample, &GUID_NULL, S_OK, (IUnknown *)sample);
	IMFSample_Release(sample);
	if (!(stream->first = item->next))
		stream->last = NULL;
	if (item->token)
		IUnknown_Release(item->token);
	LocalFree(item);
	return TRUE;
}

/* Gives what can be given and says whether a request is still open. */
static BOOL answer_all(media_source *source)
{
	BOOL open = FALSE, all_ended = TRUE;
	DWORD index;
	if (source->state != STARTED)
		return FALSE;
	for (index = 0; index < source->count; ++index) {
		source_stream *const stream = &source->streams[index];
		while (stream->first && answer(source, index))
			;
		open |= stream->first != NULL;
		all_ended &= !stream->selected || stream->ended;
	}
	if (all_ended && !source->presented) {
		source->presented = TRUE;
		IMFMediaEventQueue_QueueEventParamVar(source->events, MEEndOfPresentation, &GUID_NULL, S_OK, NULL);
	}
	return open;
}

static DWORD WINAPI deliver(void *argument)
{
	media_source *const source = argument;
	while (!source->leaving) {
		BOOL open;
		EnterCriticalSection(&source->lock);
		open = answer_all(source);
		LeaveCriticalSection(&source->lock);
		/* No more of the file is read than the open requests need. */
		if (!open || !feed(source))
			WaitForSingleObject(source->news, INFINITE);
	}
	return 0;
}

/* ---- the streams ---- */

static source_stream *stream_from(IMFMediaStream *self) { return (source_stream *)self; }

static HRESULT WINAPI stream_query(IMFMediaStream *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFMediaEventGenerator) || guid_equal(iid, &IID_IMFMediaStream) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFMediaStream_AddRef(self);
	return S_OK;
}

static ULONG WINAPI stream_reference(IMFMediaStream *self) { return IMFMediaSource_AddRef(&stream_from(self)->source->face); }
static ULONG WINAPI stream_release(IMFMediaStream *self) { return IMFMediaSource_Release(&stream_from(self)->source->face); }

static HRESULT WINAPI stream_get_event(IMFMediaStream *self, DWORD flags, IMFMediaEvent **out)
{
	return IMFMediaEventQueue_GetEvent(stream_from(self)->events, flags, out);
}

static HRESULT WINAPI stream_begin_event(IMFMediaStream *self, IMFAsyncCallback *callback, IUnknown *state)
{
	return IMFMediaEventQueue_BeginGetEvent(stream_from(self)->events, callback, state);
}

static HRESULT WINAPI stream_end_event(IMFMediaStream *self, IMFAsyncResult *result, IMFMediaEvent **out)
{
	return IMFMediaEventQueue_EndGetEvent(stream_from(self)->events, result, out);
}

static HRESULT WINAPI stream_queue_event(IMFMediaStream *self, MediaEventType type, REFGUID extended, HRESULT code, const PROPVARIANT *value)
{
	return IMFMediaEventQueue_QueueEventParamVar(stream_from(self)->events, type, extended, code, value);
}

static HRESULT WINAPI stream_source(IMFMediaStream *self, IMFMediaSource **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (stream_from(self)->source->state == SHUT)
		return MF_E_SHUTDOWN;
	*out = &stream_from(self)->source->face;
	IMFMediaSource_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI stream_about(IMFMediaStream *self, IMFStreamDescriptor **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (stream_from(self)->source->state == SHUT)
		return MF_E_SHUTDOWN;
	*out = stream_from(self)->descriptor;
	IMFStreamDescriptor_AddRef(*out);
	return S_OK;
}

static HRESULT add_request(source_stream *stream, IUnknown *token)
{
	request *item;
	if (stream->source->state == SHUT)
		return MF_E_SHUTDOWN;
	if (stream->source->state == STOPPED || !stream->selected)
		return MF_E_INVALIDREQUEST;
	if (stream->ended)
		return MF_E_END_OF_STREAM;
	if (!(item = LocalAlloc(LPTR, sizeof *item)))
		return E_OUTOFMEMORY;
	if ((item->token = token))
		IUnknown_AddRef(token);
	if (stream->last)
		stream->last->next = item;
	else
		stream->first = item;
	stream->last = item;
	SetEvent(stream->source->news);
	return S_OK;
}

static HRESULT WINAPI stream_request(IMFMediaStream *self, IUnknown *token)
{
	media_source *const source = stream_from(self)->source;
	HRESULT status;
	EnterCriticalSection(&source->lock);
	status = add_request(stream_from(self), token);
	LeaveCriticalSection(&source->lock);
	return status;
}

static IMFMediaStreamVtbl stream_table = {
	stream_query, stream_reference, stream_release, stream_get_event, stream_begin_event, stream_end_event, stream_queue_event, stream_source, stream_about,
	stream_request
};

/* ---- the source ---- */

static HRESULT WINAPI source_query(IMFMediaSource *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFMediaEventGenerator) || guid_equal(iid, &IID_IMFMediaSource) ? (void *)self :
		guid_equal(iid, &IID_IRavenSource) ? (void *)&((media_source *)self)->raven : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFMediaSource_AddRef(self);
	return S_OK;
}

static ULONG WINAPI source_reference(IMFMediaSource *self) { return (ULONG)InterlockedIncrement(&((media_source *)self)->references); }

static HRESULT WINAPI source_shutdown(IMFMediaSource *self)
{
	media_source *const source = (media_source *)self;
	HANDLE thread;
	DWORD index;
	EnterCriticalSection(&source->lock);
	if (source->state == SHUT) {
		LeaveCriticalSection(&source->lock);
		return MF_E_SHUTDOWN;
	}
	source->state = SHUT;
	thread = source->thread;
	source->thread = NULL;
	LeaveCriticalSection(&source->lock);
	InterlockedExchange(&source->leaving, 1);
	SetEvent(source->news);
	if (thread) {
		WaitForSingleObject(thread, INFINITE);
		CloseHandle(thread);
	}
	for (index = 0; index < source->count; ++index) {
		forget_requests(&source->streams[index]);
		IMFMediaEventQueue_Shutdown(source->streams[index].events);
	}
	IMFMediaEventQueue_Shutdown(source->events);
	RavenMediaClose(source->media);
	source->media = NULL;
	IMFByteStream_Close(source->bytes);
	return S_OK;
}

static void free_source(media_source *source)
{
	DWORD index;
	for (index = 0; index < source->count; ++index) {
		if (source->streams[index].events)
			IMFMediaEventQueue_Release(source->streams[index].events);
		if (source->streams[index].descriptor)
			IMFStreamDescriptor_Release(source->streams[index].descriptor);
	}
	if (source->media)
		RavenMediaClose(source->media);
	if (source->events)
		IMFMediaEventQueue_Release(source->events);
	if (source->news)
		CloseHandle(source->news);
	IMFByteStream_Release(source->bytes);
	DeleteCriticalSection(&source->lock);
	LocalFree(source->buffer);
	LocalFree(source);
}

static ULONG WINAPI source_release(IMFMediaSource *self)
{
	const LONG left = InterlockedDecrement(&((media_source *)self)->references);
	if (!left) {
		source_shutdown(self);
		free_source((media_source *)self);
	}
	return (ULONG)left;
}

static HRESULT WINAPI source_get_event(IMFMediaSource *self, DWORD flags, IMFMediaEvent **out)
{
	return IMFMediaEventQueue_GetEvent(((media_source *)self)->events, flags, out);
}

static HRESULT WINAPI source_begin_event(IMFMediaSource *self, IMFAsyncCallback *callback, IUnknown *state)
{
	return IMFMediaEventQueue_BeginGetEvent(((media_source *)self)->events, callback, state);
}

static HRESULT WINAPI source_end_event(IMFMediaSource *self, IMFAsyncResult *result, IMFMediaEvent **out)
{
	return IMFMediaEventQueue_EndGetEvent(((media_source *)self)->events, result, out);
}

static HRESULT WINAPI source_queue_event(IMFMediaSource *self, MediaEventType type, REFGUID extended, HRESULT code, const PROPVARIANT *value)
{
	return IMFMediaEventQueue_QueueEventParamVar(((media_source *)self)->events, type, extended, code, value);
}

static HRESULT WINAPI source_characteristics(IMFMediaSource *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = 0;
	if (((media_source *)self)->state == SHUT)
		return MF_E_SHUTDOWN;
	*out = MFMEDIASOURCE_CAN_PAUSE | MFMEDIASOURCE_CAN_SEEK;
	return S_OK;
}

static HRESULT WINAPI source_present(IMFMediaSource *self, IMFPresentationDescriptor **out)
{
	media_source *const source = (media_source *)self;
	IMFStreamDescriptor *streams[MOST_STREAMS];
	BOOL seen[2] = {FALSE, FALSE};
	DWORD index;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (source->state == SHUT)
		return MF_E_SHUTDOWN;
	for (index = 0; index < source->count; ++index)
		streams[index] = source->streams[index].descriptor;
	if (FAILED(status = MFCreatePresentationDescriptor(source->count, streams, out)))
		return status;
	/* The first stream of each kind is the one to play. */
	for (index = 0; index < source->count; ++index) {
		BOOL *const other = &seen[source->streams[index].about.video != 0];
		if (!*other)
			IMFPresentationDescriptor_SelectStream(*out, index);
		*other = TRUE;
	}
	if (source->duration >= 0)
		IMFPresentationDescriptor_SetUINT64(*out, &MF_PD_DURATION, (UINT64)source->duration);
	return S_OK;
}

static HRESULT select_streams(media_source *source, IMFPresentationDescriptor *wanted)
{
	DWORD count, index;
	HRESULT status = IMFPresentationDescriptor_GetStreamDescriptorCount(wanted, &count);
	if (FAILED(status) || count != source->count)
		return FAILED(status) ? status : E_INVALIDARG;
	for (index = 0; index < count; ++index) {
		IMFStreamDescriptor *stream;
		WINBOOL selected;
		if (FAILED(status = IMFPresentationDescriptor_GetStreamDescriptorByIndex(wanted, index, &selected, &stream)))
			return status;
		IMFStreamDescriptor_Release(stream);
		if (stream != source->streams[index].descriptor)
			return E_INVALIDARG;
		source->streams[index].selected = selected;
	}
	return S_OK;
}

/* Has the host deliver the selected streams from a time on. */
static HRESULT run_from(media_source *source, INT64 time)
{
	RavenMediaChoice choices[MOST_STREAMS];
	DWORD index;
	for (index = 0; index < source->count; ++index) {
		source_stream *const stream = &source->streams[index];
		choices[index] = stream->choice;
		if (!stream->selected)
			choices[index].kind = RAVEN_MEDIA_SKIPPED;
		stream->ended = FALSE;
		forget_requests(stream);
	}
	source->presented = FALSE;
	return RavenMediaStart(source->media, &time, choices, source->count) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

static HRESULT start_source(media_source *source, IMFPresentationDescriptor *wanted, const PROPVARIANT *position)
{
	const BOOL moves = position->vt != VT_EMPTY, runs = source->state != STOPPED;
	DWORD index;
	HRESULT status;
	if (source->state == SHUT)
		return MF_E_SHUTDOWN;
	if (moves && (position->vt != VT_I8 || position->hVal.QuadPart < 0))
		return MF_E_UNSUPPORTED_TIME_FORMAT;
	if (FAILED(status = select_streams(source, wanted)))
		return status;
	/* Without a position a paused source goes on where it is, and a stopped one begins at the start. */
	if ((moves || !runs) && FAILED(status = run_from(source, moves ? position->hVal.QuadPart : 0)))
		return status;
	source->state = STARTED;
	for (index = 0; index < source->count; ++index) {
		source_stream *const stream = &source->streams[index];
		if (!stream->selected)
			continue;
		IMFMediaEventQueue_QueueEventParamUnk(source->events, stream->announced ? MEUpdatedStream : MENewStream, &GUID_NULL, S_OK, (IUnknown *)&stream->face);
		stream->announced = TRUE;
	}
	IMFMediaEventQueue_QueueEventParamVar(source->events, moves && runs ? MESourceSeeked : MESourceStarted, &GUID_NULL, S_OK, position);
	for (index = 0; index < source->count; ++index)
		if (source->streams[index].selected)
			IMFMediaEventQueue_QueueEventParamVar(source->streams[index].events, moves && runs ? MEStreamSeeked : MEStreamStarted, &GUID_NULL, S_OK, position);
	SetEvent(source->news);
	return S_OK;
}

static HRESULT WINAPI source_start(IMFMediaSource *self, IMFPresentationDescriptor *wanted, const GUID *format, const PROPVARIANT *position)
{
	media_source *const source = (media_source *)self;
	HRESULT status;
	if (!wanted || !position)
		return E_INVALIDARG;
	if (format && !guid_equal(format, &GUID_NULL))
		return MF_E_UNSUPPORTED_TIME_FORMAT;
	EnterCriticalSection(&source->lock);
	status = start_source(source, wanted, position);
	LeaveCriticalSection(&source->lock);
	return status;
}

/* Stops or pauses, and says so for the source and for each of its streams. */
static HRESULT halt(media_source *source, int state, MediaEventType said, MediaEventType stream_said)
{
	HRESULT status = source->state == SHUT ? MF_E_SHUTDOWN : S_OK;
	DWORD index;
	EnterCriticalSection(&source->lock);
	if (SUCCEEDED(status) && state == PAUSED && source->state != STARTED)
		status = MF_E_INVALID_STATE_TRANSITION;
	if (SUCCEEDED(status)) {
		source->state = state;
		for (index = 0; index < source->count; ++index) {
			if (state == STOPPED)
				forget_requests(&source->streams[index]);
			if (source->streams[index].selected)
				IMFMediaEventQueue_QueueEventParamVar(source->streams[index].events, stream_said, &GUID_NULL, S_OK, NULL);
		}
		IMFMediaEventQueue_QueueEventParamVar(source->events, said, &GUID_NULL, S_OK, NULL);
	}
	LeaveCriticalSection(&source->lock);
	return status;
}

static HRESULT WINAPI source_stop(IMFMediaSource *self) { return halt((media_source *)self, STOPPED, MESourceStopped, MEStreamStopped); }
static HRESULT WINAPI source_pause(IMFMediaSource *self) { return halt((media_source *)self, PAUSED, MESourcePaused, MEStreamPaused); }

static IMFMediaSourceVtbl source_table = {
	source_query, source_reference, source_release, source_get_event, source_begin_event, source_end_event, source_queue_event, source_characteristics,
	source_present, source_start, source_stop, source_pause, source_shutdown
};

/* ---- decoded streams ---- */

static HRESULT WINAPI raven_query(IRavenSource *self, REFIID iid, void **out) { return source_query(&source_of_raven(self)->face, iid, out); }
static ULONG WINAPI raven_reference(IRavenSource *self) { return source_reference(&source_of_raven(self)->face); }
static ULONG WINAPI raven_release(IRavenSource *self) { return source_release(&source_of_raven(self)->face); }

static HRESULT WINAPI raven_type(IRavenSource *self, DWORD index, IMFMediaType *wanted, BOOL choose, IMFMediaType **whole)
{
	media_source *const source = source_of_raven(self);
	source_stream *const stream = &source->streams[index];
	RavenMediaChoice choice;
	IMFMediaType *stored = NULL;
	IMFMediaTypeHandler *handler;
	GUID stored_subtype, subtype;
	HRESULT status;
	if (index >= source->count)
		return MF_E_INVALIDSTREAMNUMBER;
	if (FAILED(status = IMFStreamDescriptor_GetMediaTypeHandler(stream->descriptor, &handler)))
		return status;
	status = IMFMediaTypeHandler_GetMediaTypeByIndex(handler, 0, &stored);
	IMFMediaTypeHandler_Release(handler);
	if (FAILED(status))
		return status;
	/* Asked for what the file has, the stream is delivered as it is. */
	if (stream->about.format >= RAVEN_MEDIA_H264 && SUCCEEDED(IMFMediaType_GetGUID(stored, &MF_MT_SUBTYPE, &stored_subtype)) &&
		SUCCEEDED(IMFMediaType_GetGUID(wanted, &MF_MT_SUBTYPE, &subtype)) && guid_equal(&stored_subtype, &subtype)) {
		choice = (RavenMediaChoice){RAVEN_MEDIA_STORED};
		*whole = stored;
	} else {
		IMFMediaType_Release(stored);
		if (FAILED(status = decoded_type(&stream->about, wanted, &choice, whole)))
			return status;
	}
	if (choose) {
		EnterCriticalSection(&source->lock);
		stream->choice = choice;
		LeaveCriticalSection(&source->lock);
	}
	return S_OK;
}

static IRavenSourceVtbl raven_table = {raven_query, raven_reference, raven_release, raven_type};

/* ---- opening ---- */

static HRESULT add_stream(media_source *source, DWORD index)
{
	source_stream *const stream = &source->streams[source->count];
	RavenMediaStreamAbout about;
	IMFMediaTypeHandler *handler;
	IMFMediaType *type;
	BYTE *extra = NULL;
	HRESULT status;
	if (!RavenMediaStream(source->media, index, &about, NULL, 0))
		return MF_E_INVALID_FORMAT;
	if (about.extra && (extra = LocalAlloc(LPTR, about.extra)))
		RavenMediaStream(source->media, index, &about, extra, about.extra);
	status = stored_type(&about, extra, &type);
	LocalFree(extra);
	if (FAILED(status))
		return status;
	stream->face.lpVtbl = &stream_table;
	stream->source = source;
	stream->about = about;
	stream->choice.kind = RAVEN_MEDIA_STORED;
	++source->count;
	if (SUCCEEDED(status = MFCreateEventQueue(&stream->events)))
		status = MFCreateStreamDescriptor(index, 1, &type, &stream->descriptor);
	if (SUCCEEDED(status) && SUCCEEDED(status = IMFStreamDescriptor_GetMediaTypeHandler(stream->descriptor, &handler))) {
		status = IMFMediaTypeHandler_SetCurrentMediaType(handler, type);
		IMFMediaTypeHandler_Release(handler);
	}
	IMFMediaType_Release(type);
	return status;
}

/* Reads as much of the file as it takes to know its streams. */
static HRESULT describe_source(media_source *source)
{
	RavenMediaAbout about;
	DWORD state, index;
	HRESULT status = S_OK;
	while ((state = RavenMediaDescribe(source->media, &about)) == RAVEN_MEDIA_WAITING)
		if (!feed(source))
			WaitForSingleObject(source->news, INFINITE);
	if (state != RAVEN_MEDIA_READY || !about.stream_count || about.stream_count > MOST_STREAMS)
		return MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
	source->duration = about.duration;
	for (index = 0; SUCCEEDED(status) && index < about.stream_count; ++index)
		status = add_stream(source, index);
	return status;
}

HRESULT open_source(IMFByteStream *bytes, IMFMediaSource **out)
{
	media_source *source;
	QWORD size;
	HRESULT status = IMFByteStream_GetLength(bytes, &size);
	if (FAILED(status))
		return status;
	if (!(source = LocalAlloc(LPTR, sizeof *source)))
		return E_OUTOFMEMORY;
	source->face.lpVtbl = &source_table;
	source->raven.lpVtbl = &raven_table;
	source->references = 1;
	source->bytes = bytes;
	IMFByteStream_AddRef(bytes);
	InitializeCriticalSection(&source->lock);
	source->buffer = LocalAlloc(0, LONGEST_READ);
	source->news = CreateEventW(NULL, FALSE, FALSE, NULL);
	status = source->buffer && source->news ? MFCreateEventQueue(&source->events) : E_OUTOFMEMORY;
	if (SUCCEEDED(status) && !(source->media = RavenMediaOpen(&size, source->news)))
		status = MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
	if (SUCCEEDED(status))
		status = describe_source(source);
	if (SUCCEEDED(status) && !(source->thread = CreateThread(NULL, 0, deliver, source, 0, NULL)))
		status = HRESULT_FROM_WIN32(GetLastError());
	if (FAILED(status)) {
		free_source(source);
		return status;
	}
	*out = &source->face;
	return S_OK;
}
