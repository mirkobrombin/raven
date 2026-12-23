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

static HRESULT WINAPI listener_invoke(IMFAsyncCallback *face, IMFAsyncResult *result)
{
	listener *const self = (listener *)face;
	reader *const owner = self->reader;
	IMFMediaEventGenerator *const from = self->index == MAXDWORD ? (IMFMediaEventGenerator *)owner->source :
		(IMFMediaEventGenerator *)owner->streams[self->index].stream;
	IMFMediaEvent *event;
	MediaEventType type = MEUnknown;
	HRESULT status = S_OK;
	PROPVARIANT value;
	BOOL closed;
	if (FAILED(IMFMediaEventGenerator_EndGetEvent(from, result, &event)))
		return S_OK;
	PropVariantInit(&value);
	IMFMediaEvent_GetType(event, &type);
	IMFMediaEvent_GetStatus(event, &status);
	IMFMediaEvent_GetValue(event, &value);
	EnterCriticalSection(&owner->lock);
	if (self->index == MAXDWORD)
		source_event(owner, type, status, &value);
	else
		stream_event(&owner->streams[self->index], type, status, &value);
	if (!owner->calling) {
		owner->calling = TRUE;
		while (owner->callback && !owner->closed && call_back(owner))
			;
		owner->calling = FALSE;
	}
	closed = owner->closed;
	LeaveCriticalSection(&owner->lock);
	WakeAllConditionVariable(&owner->arrived);
	PropVariantClear(&value);
	IMFMediaEvent_Release(event);
	if (!closed)
		IMFMediaEventGenerator_BeginGetEvent(from, face, NULL);
	return S_OK;
}

static IMFAsyncCallbackVtbl listener_table = {listener_query, listener_reference, listener_release, listener_parameters, listener_invoke};

/* ---- running the source ---- */

/* Starts the source with the streams selected now, at a time or, without one, at the beginning. */
static HRESULT start(reader *self, const LONGLONG *time)
{
	PROPVARIANT position;
	DWORD index;
	HRESULT status;
	PropVariantInit(&position);
	if (time) {
		position.vt = VT_I8;
		position.hVal.QuadPart = *time;
	}
	for (index = 0; index < self->count; ++index) {
		reader_stream *const stream = &self->streams[index];
		if (stream->selected)
			IMFPresentationDescriptor_SelectStream(self->presentation, index);
		else
			IMFPresentationDescriptor_DeselectStream(self->presentation, index);
		drop_deliveries(stream);
		stream->ended = FALSE;
		if (stream->selected)
			++stream->starting;
	}
	status = IMFMediaSource_Start(self->source, self->presentation, &GUID_NULL, &position);
	for (index = 0; FAILED(status) && index < self->count; ++index)
		if (self->streams[index].selected)
			--self->streams[index].starting;
	self->runs = SUCCEEDED(status);
	self->begun |= self->runs;
	return status;
}

/* Goes on where the streams are after the program changed what it wants of them. */
static HRESULT ensure_started(reader *self)
{
	LONGLONG least = MAXLONGLONG;
	DWORD index;
	if (self->runs)
		return S_OK;
	for (index = 0; index < self->count; ++index)
		if (self->streams[index].selected) {
			const LONGLONG from = self->streams[index].reached ? self->streams[index].reached : self->position;
			least = from < least ? from : least;
		}
	return start(self, self->begun && least != MAXLONGLONG ? &least : NULL);
}

static BOOL find_stream(const reader *self, DWORD index, DWORD *out)
{
	const BOOL video = index == (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
	DWORD at;
	if (video || index == (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM) {
		for (at = 0; at < self->count && self->streams[at].video != video; ++at)
			;
		index = at;
	}
	*out = index;
	return index < self->count;
}

/* ---- the interface ---- */

static HRESULT WINAPI reader_query(IMFSourceReader *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFSourceReader) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFSourceReader_AddRef(face);
	return S_OK;
}

/* The program's references are the upper half of the count and the listeners' the lower half, which the program's together hold once. */
enum { PROGRAM = 0x10000 };

static ULONG WINAPI reader_reference(IMFSourceReader *face) { return (ULONG)InterlockedExchangeAdd(&((reader *)face)->references, PROGRAM) / PROGRAM + 1; }

static ULONG WINAPI reader_release(IMFSourceReader *face)
{
	reader *const self = (reader *)face;
	const LONG left = InterlockedExchangeAdd(&self->references, -PROGRAM) - PROGRAM;
	if (left >= PROGRAM)
		return (ULONG)left / PROGRAM;
	EnterCriticalSection(&self->lock);
	self->closed = TRUE;
	LeaveCriticalSection(&self->lock);
	if (self->closes_source)
		IMFMediaSource_Shutdown(self->source);
	else
		IMFMediaSource_Stop(self->source);
	listener_release(&self->listener.face);
	return 0;
}

static void free_reader(reader *self)
{
	DWORD index;
	for (index = 0; index < self->count; ++index) {
		reader_stream *const stream = &self->streams[index];
		drop_deliveries(stream);
		if (stream->stream)
			IMFMediaStream_Release(stream->stream);
		if (stream->descriptor)
			IMFStreamDescriptor_Release(stream->descriptor);
		if (stream->type)
			IMFMediaType_Release(stream->type);
	}
	if (self->callback)
		IMFSourceReaderCallback_Release(self->callback);
	if (self->raven)
		self->raven->lpVtbl->Release(self->raven);
	if (self->presentation)
		IMFPresentationDescriptor_Release(self->presentation);
	IMFMediaSource_Release(self->source);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
}

static HRESULT WINAPI reader_selection(IMFSourceReader *face, DWORD index, WINBOOL *out)
{
	reader *const self = (reader *)face;
	if (!out)
		return E_POINTER;
	if (!find_stream(self, index, &index))
		return MF_E_INVALIDSTREAMNUMBER;
	*out = self->streams[index].selected;
	return S_OK;
}

static HRESULT WINAPI reader_select(IMFSourceReader *face, DWORD index, WINBOOL selected)
{
	reader *const self = (reader *)face;
	const BOOL all = index == (DWORD)MF_SOURCE_READER_ALL_STREAMS;
	DWORD at;
	if (!all && !find_stream(self, index, &index))
		return MF_E_INVALIDSTREAMNUMBER;
	EnterCriticalSection(&self->lock);
	for (at = all ? 0 : index; at < (all ? self->count : index + 1); ++at)
		if (self->streams[at].selected != (selected != 0)) {
			self->streams[at].selected = selected != 0;
			self->runs = FALSE;
		}
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static HRESULT WINAPI reader_native_type(IMFSourceReader *face, DWORD index, DWORD number, IMFMediaType **out)
{
	reader *const self = (reader *)face;
	IMFMediaTypeHandler *handler;
	IMFMediaType *type, *copy;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!find_stream(self, index, &index))
		return MF_E_INVALIDSTREAMNUMBER;
	if (FAILED(status = IMFStreamDescriptor_GetMediaTypeHandler(self->streams[index].descriptor, &handler)))
		return status;
	status = number == (DWORD)MF_SOURCE_READER_CURRENT_TYPE_INDEX ? IMFMediaTypeHandler_GetCurrentMediaType(handler, &type) :
		IMFMediaTypeHandler_GetMediaTypeByIndex(handler, number, &type);
	IMFMediaTypeHandler_Release(handler);
	if (FAILED(status))
		return status;
	/* The program may change what it gets. */
	if (SUCCEEDED(status = MFCreateMediaType(&copy))) {
		IMFMediaType_CopyAllItems(type, (IMFAttributes *)copy);
		*out = copy;
	}
	IMFMediaType_Release(type);
	return status;
}

static HRESULT WINAPI reader_type(IMFSourceReader *face, DWORD index, IMFMediaType **out)
{
	reader *const self = (reader *)face;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!find_stream(self, index, &index))
		return MF_E_INVALIDSTREAMNUMBER;
	if (SUCCEEDED(status = MFCreateMediaType(out)))
		IMFMediaType_CopyAllItems(self->streams[index].type, (IMFAttributes *)*out);
	return status;
}

/* A source that cannot decode is only read in the types it has. */
static HRESULT find_type(reader *self, DWORD index, IMFMediaType *wanted, IMFMediaType **out)
{
	IMFMediaTypeHandler *handler;
	DWORD count = 0, at, flags;
	HRESULT status = IMFStreamDescriptor_GetMediaTypeHandler(self->streams[index].descriptor, &handler);
	if (FAILED(status))
		return status;
	IMFMediaTypeHandler_GetMediaTypeCount(handler, &count);
	for (at = 0, status = MF_E_TOPO_CODEC_NOT_FOUND; at < count && FAILED(status); ++at) {
		IMFMediaType *type;
		if (FAILED(IMFMediaTypeHandler_GetMediaTypeByIndex(handler, at, &type)))
			break;
		flags = 0;
		IMFMediaType_IsEqual(type, wanted, &flags);
		if (flags & MF_MEDIATYPE_EQUAL_MAJOR_TYPES && flags & MF_MEDIATYPE_EQUAL_FORMAT_TYPES &&
			SUCCEEDED(status = IMFMediaTypeHandler_SetCurrentMediaType(handler, type)))
			*out = type;
		else
			IMFMediaType_Release(type);
	}
	IMFMediaTypeHandler_Release(handler);
	return status;
}

static HRESULT WINAPI reader_set_type(IMFSourceReader *face, DWORD index, DWORD *reserved, IMFMediaType *wanted)
{
	reader *const self = (reader *)face;
	IMFMediaType *type;
	HRESULT status;
	if (!wanted || reserved)
		return E_INVALIDARG;
	if (!find_stream(self, index, &index))
		return MF_E_INVALIDSTREAMNUMBER;
	EnterCriticalSection(&self->lock);
	if (self->streams[index].wanted)
		status = MF_E_INVALIDREQUEST;
	else
		status = self->raven ? self->raven->lpVtbl->Type(self->raven, index, wanted, TRUE, &type) : find_type(self, index, wanted, &type);
	if (SUCCEEDED(status)) {
		IMFMediaType_Release(self->streams[index].type);
		self->streams[index].type = type;
		self->streams[index].changed = self->streams[index].reached != 0;
		self->runs = FALSE;
	}
	LeaveCriticalSection(&self->lock);
	return status == MF_E_INVALIDMEDIATYPE ? MF_E_TOPO_CODEC_NOT_FOUND : status;
}

static HRESULT WINAPI reader_seek(IMFSourceReader *face, REFGUID format, REFPROPVARIANT position)
{
	reader *const self = (reader *)face;
	DWORD index;
	HRESULT status = S_OK;
	if (!format || !position)
		return E_INVALIDARG;
	if (!same(format, &GUID_NULL))
		return MF_E_UNSUPPORTED_TIME_FORMAT;
	if (position->vt != VT_I8)
		return MF_E_INVALIDREQUEST;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < self->count; ++index)
		if (self->streams[index].wanted)
			status = MF_E_INVALIDREQUEST;
	if (SUCCEEDED(status)) {
		for (index = 0; index < self->count; ++index)
			self->streams[index].reached = 0;
		self->position = position->hVal.QuadPart;
		status = start(self, &self->position);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* Which stream a read of any of them goes to: one that has something ready, else the one read longest ago. */
static DWORD any_stream(reader *self)
{
	DWORD at, chosen = self->count;
	for (at = 0; at < self->count; ++at) {
		const DWORD index = (self->next + at) % self->count;
		reader_stream *const stream = &self->streams[index];
		if (!stream->selected)
			continue;
		if (stream->first)
			return index;
		if (chosen == self->count || (self->streams[chosen].ended && !stream->ended))
			chosen = index;
	}
	return chosen;
}

/* What a read gives back, for one the program waits for. */
static HRESULT give(delivery *item, reader_stream *stream, DWORD index, DWORD *actual, DWORD *flags, LONGLONG *time, IMFSample **out)
{
	const HRESULT status = item->status;
	if (actual)
		*actual = index;
	*flags = item->flags;
	if (time)
		*time = item->time;
	if (out)
		*out = item->sample;
	else if (item->sample)
		IMFSample_Release(item->sample);
	if (item->sample)
		stream->reached = item->time + 1;
	LocalFree(item);
	return status;
}

static HRESULT read_now(reader *self, DWORD index, DWORD control, DWORD *actual, DWORD *flags, LONGLONG *time, IMFSample **out)
{
	reader_stream *const stream = &self->streams[index];
	if (stream->ended && !stream->first)
		deliver(stream, NULL, 0, MF_SOURCE_READERF_ENDOFSTREAM, S_OK);
	if (!stream->first && !(control & MF_SOURCE_READER_CONTROLF_DRAIN)) {
		stream->wanted = 1;
		request(stream);
		while (!stream->first && SUCCEEDED(self->failed))
			SleepConditionVariableCS(&self->arrived, &self->lock, INFINITE);
		stream->wanted = 0;
	}
	if (stream->first)
		return give(take(stream), stream, index, actual, flags, time, out);
	*flags = FAILED(self->failed) ? MF_SOURCE_READERF_ERROR : 0;
	return self->failed;
}

static HRESULT read_later(reader *self, DWORD index)
{
	reader_stream *const stream = &self->streams[index];
	++stream->wanted;
	if (stream->ended)
		deliver(stream, NULL, 0, MF_SOURCE_READERF_ENDOFSTREAM, S_OK);
	request(stream);
	if (!stream->first)
		return S_OK;
	/* The answer is there already, and still comes from another thread than the one that asks. */
	return tell_later(self);
}

static HRESULT WINAPI reader_read(IMFSourceReader *face, DWORD index, DWORD control, DWORD *actual, DWORD *flags, LONGLONG *time, IMFSample **out)
{
	reader *const self = (reader *)face;
	HRESULT status;
	if (out)
		*out = NULL;
	if (self->callback ? (actual || flags || time || out) : !flags)
		return self->callback ? E_INVALIDARG : E_POINTER;
	EnterCriticalSection(&self->lock);
	if (index == (DWORD)MF_SOURCE_READER_ANY_STREAM)
		index = any_stream(self);
	else if (!find_stream(self, index, &index))
		index = self->count;
	if (index == self->count)
		status = MF_E_INVALIDSTREAMNUMBER;
	else if (FAILED(self->failed))
		status = self->failed;
	else if (!self->streams[index].selected)
		status = MF_E_INVALIDREQUEST;
	else if (SUCCEEDED(status = ensure_started(self))) {
		self->next = index + 1;
		status = self->callback ? read_later(self, index) : read_now(self, index, control, actual, flags, time, out);
	}
	if (flags && FAILED(status))
		*flags = MF_SOURCE_READERF_ERROR;
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI reader_flush(IMFSourceReader *face, DWORD index)
{
	reader *const self = (reader *)face;
	const BOOL all = index == (DWORD)MF_SOURCE_READER_ALL_STREAMS;
	DWORD at;
	HRESULT status = S_OK;
	if (!all && !find_stream(self, index, &index))
		return MF_E_INVALIDSTREAMNUMBER;
	EnterCriticalSection(&self->lock);
	for (at = all ? 0 : index; at < (all ? self->count : index + 1); ++at) {
		drop_deliveries(&self->streams[at]);
		self->streams[at].wanted = 0;
	}
	/* What the source was asked for already belongs to before; it starts again at the next read. */
	self->runs = FALSE;
	if (self->callback) {
		if (all)
			self->all_flushed = TRUE;
		else
			self->streams[index].flushed = TRUE;
		status = tell_later(self);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI reader_service(IMFSourceReader *face, DWORD index, REFGUID service, REFIID iid, LPVOID *out)
{
	reader *const self = (reader *)face;
	IMFGetService *services;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	/* The streams are decoded on the way in, so no decoder can be reached here. */
	if (index != (DWORD)MF_SOURCE_READER_MEDIASOURCE)
		return find_stream(self, index, &index) ? MF_E_UNSUPPORTED_SERVICE : MF_E_INVALIDSTREAMNUMBER;
	if (same(service, &GUID_NULL))
		return IMFMediaSource_QueryInterface(self->source, iid, out);
	if (FAILED(IMFMediaSource_QueryInterface(self->source, &IID_IMFGetService, (void **)&services)))
		return MF_E_UNSUPPORTED_SERVICE;
	status = IMFGetService_GetService(services, service, iid, out);
	IMFGetService_Release(services);
	return status;
}

static HRESULT WINAPI reader_attribute(IMFSourceReader *face, DWORD index, REFGUID key, PROPVARIANT *out)
{
	reader *const self = (reader *)face;
	if (!key || !out)
		return E_POINTER;
	PropVariantInit(out);
	if (index == (DWORD)MF_SOURCE_READER_MEDIASOURCE) {
		if (!same(key, &MF_SOURCE_READER_MEDIASOURCE_CHARACTERISTICS))
			return IMFPresentationDescriptor_GetItem(self->presentation, key, out);
		out->vt = VT_UI4;
		return IMFMediaSource_GetCharacteristics(self->source, &out->ulVal);
	}
	if (!find_stream(self, index, &index))
		return MF_E_INVALIDSTREAMNUMBER;
	return IMFStreamDescriptor_GetItem(self->streams[index].descriptor, key, out);
}

static IMFSourceReaderVtbl reader_table = {
	reader_query, reader_reference, reader_release, reader_selection, reader_select, reader_native_type, reader_type, reader_set_type, reader_seek,
	reader_read, reader_flush, reader_service, reader_attribute
};

/* ---- making one ---- */

static HRESULT add_stream(reader *self, DWORD index)
{
	reader_stream *const stream = &self->streams[index];
	WINBOOL selected;
	GUID major;
	HRESULT status = IMFPresentationDescriptor_GetStreamDescriptorByIndex(self->presentation, index, &selected, &stream->descriptor);
	if (FAILED(status))
		return status;
	stream->listener = (listener){{&listener_table}, self, index};
	stream->selected = selected;
	self->count = index + 1;
	if (FAILED(status = reader_native_type(&self->face, index, 0, &stream->type)))
		return status;
	stream->video = SUCCEEDED(IMFMediaType_GetMajorType(stream->type, &major)) && same(&major, &MFMediaType_Video);
	return S_OK;
}

static HRESULT make_reader(IMFMediaSource *source, IMFAttributes *attributes, BOOL own, IMFSourceReader **out)
{
	IMFPresentationDescriptor *presentation;
	UINT32 keep = 0;
	reader *self;
	DWORD count, index;
	HRESULT status = IMFMediaSource_CreatePresentationDescriptor(source, &presentation);
	if (FAILED(status))
		return status;
	IMFPresentationDescriptor_GetStreamDescriptorCount(presentation, &count);
	if (!(self = LocalAlloc(LPTR, sizeof *self + count * sizeof *self->streams))) {
		IMFPresentationDescriptor_Release(presentation);
		return E_OUTOFMEMORY;
	}
	self->face.lpVtbl = &reader_table;
	self->listener = (listener){{&listener_table}, self, MAXDWORD};
	self->references = PROGRAM + 1;
	self->presentation = presentation;
	self->source = source;
	IMFMediaSource_AddRef(source);
	InitializeCriticalSection(&self->lock);
	InitializeConditionVariable(&self->arrived);
	if (attributes) {
		IMFAttributes_GetUnknown(attributes, &MF_SOURCE_READER_ASYNC_CALLBACK, &IID_IMFSourceReaderCallback, (void **)&self->callback);
		IMFAttributes_GetUINT32(attributes, &MF_SOURCE_READER_DISCONNECT_MEDIASOURCE_ON_SHUTDOWN, &keep);
	}
	self->closes_source = own || !keep;
	if (FAILED(IMFMediaSource_QueryInterface(source, &IID_IRavenSource, (void **)&self->raven)))
		self->raven = NULL;
	for (index = 0; SUCCEEDED(status) && index < count; ++index)
		status = add_stream(self, index);
	if (SUCCEEDED(status))
		status = IMFMediaSource_BeginGetEvent(source, &self->listener.face, NULL);
	if (FAILED(status)) {
		free_reader(self);
		return status;
	}
	*out = &self->face;
	return S_OK;
}

EXPORT HRESULT WINAPI MFCreateSourceReaderFromMediaSource(IMFMediaSource *source, IMFAttributes *attributes, IMFSourceReader **out)
{
	if (!source || !out)
		return E_INVALIDARG;
	*out = NULL;
	return make_reader(source, attributes, FALSE, out);
}

static HRESULT read_object(IUnknown *object, IMFAttributes *attributes, IMFSourceReader **out)
{
	IMFMediaSource *source;
	HRESULT status = IUnknown_QueryInterface(object, &IID_IMFMediaSource, (void **)&source);
	IUnknown_Release(object);
	if (FAILED(status))
		return status;
	if (FAILED(status = make_reader(source, attributes, TRUE, out)))
		IMFMediaSource_Shutdown(source);
	IMFMediaSource_Release(source);
	return status;
}

EXPORT HRESULT WINAPI MFCreateSourceReaderFromByteStream(IMFByteStream *bytes, IMFAttributes *attributes, IMFSourceReader **out)
{
	IMFSourceResolver *resolver;
	MF_OBJECT_TYPE type;
	IUnknown *object;
	HRESULT status;
	if (!bytes || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (FAILED(status = MFCreateSourceResolver(&resolver)))
		return status;
	status = IMFSourceResolver_CreateObjectFromByteStream(resolver, bytes, NULL,
		MF_RESOLUTION_MEDIASOURCE | MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE, NULL, &type, &object);
	IMFSourceResolver_Release(resolver);
	return FAILED(status) ? status : read_object(object, attributes, out);
}

EXPORT HRESULT WINAPI MFCreateSourceReaderFromURL(LPCWSTR address, IMFAttributes *attributes, IMFSourceReader **out)
{
	IMFSourceResolver *resolver;
	MF_OBJECT_TYPE type;
	IUnknown *object;
	HRESULT status;
	if (!address || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (FAILED(status = MFCreateSourceResolver(&resolver)))
		return status;
	status = IMFSourceResolver_CreateObjectFromURL(resolver, address, MF_RESOLUTION_MEDIASOURCE, NULL, &type, &object);
	IMFSourceResolver_Release(resolver);
	return FAILED(status) ? status : read_object(object, attributes, out);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	return TRUE;
}
