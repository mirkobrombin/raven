/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The sink writer over a media sink the program brings: samples go to the sink's streams as they are given, on a presentation clock that
 * runs from the first call to write. No encoder stands between, so a stream is given what its sink takes. */
#include "../raven-media/mfformats.h"
#include <cguid.h>
#include <mfreadwrite.h>

#define EXPORT __declspec(dllexport)

typedef struct {
	IMFStreamSink *sink;
	MF_SINK_WRITER_STATISTICS seen;
} sink_stream;

typedef struct {
	IMFSinkWriterEx face;
	LONG references;
	CRITICAL_SECTION lock;
	IMFMediaSink *sink;
	IMFPresentationClock *clock;
	IMFSinkWriterCallback *callback;
	DWORD count;
	sink_stream *streams;
	BOOL writing, finished, any_sample;
} sink_writer;

static const DWORD every_stream = (DWORD)MF_SINK_WRITER_ALL_STREAMS;

static HRESULT WINAPI sink_query(IMFSinkWriterEx *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFSinkWriter) || guid_equal(iid, &IID_IMFSinkWriterEx) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFSinkWriterEx_AddRef(self);
	return S_OK;
}

static ULONG WINAPI sink_reference(IMFSinkWriterEx *self) { return (ULONG)InterlockedIncrement(&((sink_writer *)self)->references); }

static void free_sink_writer(sink_writer *self)
{
	DWORD index;
	for (index = 0; index < self->count; ++index)
		IMFStreamSink_Release(self->streams[index].sink);
	LocalFree(self->streams);
	if (self->clock)
		IMFPresentationClock_Release(self->clock);
	if (self->callback)
		IMFSinkWriterCallback_Release(self->callback);
	IMFMediaSink_Release(self->sink);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
}

static ULONG WINAPI sink_release(IMFSinkWriterEx *self)
{
	const LONG left = InterlockedDecrement(&((sink_writer *)self)->references);
	if (!left)
		free_sink_writer((sink_writer *)self);
	return (ULONG)left;
}

/* ---- the streams ---- */

/* Takes over the caller's reference to the stream. */
static HRESULT keep_stream(sink_writer *self, IMFStreamSink *stream)
{
	sink_stream *const streams = LocalAlloc(LPTR, (self->count + 1) * sizeof *streams);
	if (!streams) {
		IMFStreamSink_Release(stream);
		return E_OUTOFMEMORY;
	}
	if (self->count)
		memcpy(streams, self->streams, self->count * sizeof *streams);
	streams[self->count].sink = stream;
	streams[self->count++].seen.cb = sizeof streams->seen;
	LocalFree(self->streams);
	self->streams = streams;
	return S_OK;
}

static HRESULT take_type(IMFStreamSink *stream, IMFMediaType *type)
{
	IMFMediaTypeHandler *handler;
	HRESULT status = IMFStreamSink_GetMediaTypeHandler(stream, &handler);
	if (FAILED(status))
		return status;
	status = IMFMediaTypeHandler_IsMediaTypeSupported(handler, type, NULL);
	if (SUCCEEDED(status))
		status = IMFMediaTypeHandler_SetCurrentMediaType(handler, type);
	IMFMediaTypeHandler_Release(handler);
	return status;
}

static HRESULT WINAPI sink_add(IMFSinkWriterEx *face, IMFMediaType *type, DWORD *index)
{
	sink_writer *const self = (sink_writer *)face;
	IMFStreamSink *stream = NULL;
	DWORD identifier, characteristics;
	HRESULT status;
	if (!type || !index)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (self->writing)
		status = MF_E_INVALIDREQUEST;
	else if (SUCCEEDED(status = IMFMediaSink_GetCharacteristics(self->sink, &characteristics)) && (characteristics & MEDIASINK_FIXED_STREAMS))
		status = MF_E_STREAMSINKS_FIXED;
	for (identifier = 0; SUCCEEDED(status) && !stream; ++identifier) {
		status = IMFMediaSink_AddStreamSink(self->sink, identifier, type, &stream);
		if (status == MF_E_STREAMSINK_EXISTS)
			status = S_OK;
	}
	if (SUCCEEDED(status) && SUCCEEDED(status = keep_stream(self, stream)))
		*index = self->count - 1;
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI sink_input(IMFSinkWriterEx *face, DWORD index, IMFMediaType *type, IMFAttributes *parameters)
{
	sink_writer *const self = (sink_writer *)face;
	HRESULT status;
	if (!type)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	status = index >= self->count ? MF_E_INVALIDSTREAMNUMBER : self->writing ? MF_E_INVALIDREQUEST : take_type(self->streams[index].sink, type);
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI sink_begin(IMFSinkWriterEx *face)
{
	sink_writer *const self = (sink_writer *)face;
	IMFPresentationTimeSource *time = NULL;
	HRESULT status;
	EnterCriticalSection(&self->lock);
	if (self->writing || !self->count)
		status = MF_E_INVALIDREQUEST;
	else if (SUCCEEDED(status = MFCreatePresentationClock(&self->clock)) && SUCCEEDED(status = MFCreateSystemTimeSource(&time)) &&
		SUCCEEDED(status = IMFPresentationClock_SetTimeSource(self->clock, time)) &&
		SUCCEEDED(status = IMFMediaSink_SetPresentationClock(self->sink, self->clock)) && SUCCEEDED(status = IMFPresentationClock_Start(self->clock, 0)))
		self->writing = TRUE;
	else if (self->clock) {
		IMFPresentationClock_Release(self->clock);
		self->clock = NULL;
	}
	if (time)
		IMFPresentationTimeSource_Release(time);
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- the samples ---- */

static HRESULT ready_for(const sink_writer *self, DWORD index)
{
	return !self->writing || self->finished ? MF_E_INVALIDREQUEST : index >= self->count ? MF_E_INVALIDSTREAMNUMBER : S_OK;
}

static HRESULT WINAPI sink_write(IMFSinkWriterEx *face, DWORD index, IMFSample *sample)
{
	sink_writer *const self = (sink_writer *)face;
	LONGLONG time = 0;
	DWORD size = 0;
	HRESULT status;
	if (!sample)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (SUCCEEDED(status = ready_for(self, index)) && SUCCEEDED(status = IMFSample_GetSampleTime(sample, &time)) &&
		SUCCEEDED(status = IMFSample_GetTotalLength(sample, &size)) &&
		SUCCEEDED(status = IMFStreamSink_ProcessSample(self->streams[index].sink, sample))) {
		MF_SINK_WRITER_STATISTICS *const seen = &self->streams[index].seen;
		seen->llLastTimestampReceived = seen->llLastTimestampProcessed = time;
		++seen->qwNumSamplesReceived;
		++seen->qwNumSamplesProcessed;
		seen->qwByteCountProcessed += size;
		self->any_sample = TRUE;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI sink_tick(IMFSinkWriterEx *face, DWORD index, LONGLONG time)
{
	sink_writer *const self = (sink_writer *)face;
	PROPVARIANT value;
	HRESULT status;
	EnterCriticalSection(&self->lock);
	if (SUCCEEDED(status = ready_for(self, index))) {
		value.vt = VT_I8;
		value.hVal.QuadPart = time;
		if (SUCCEEDED(status = IMFStreamSink_PlaceMarker(self->streams[index].sink, MFSTREAMSINK_MARKER_TICK, &value, NULL))) {
			self->streams[index].seen.llLastStreamTickReceived = time;
			++self->streams[index].seen.qwNumStreamTicksReceived;
		}
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* The sink has what came before, as samples are not kept here. */
static HRESULT WINAPI sink_mark(IMFSinkWriterEx *face, DWORD index, void *context)
{
	sink_writer *const self = (sink_writer *)face;
	HRESULT status;
	EnterCriticalSection(&self->lock);
	status = self->callback ? ready_for(self, index) : MF_E_INVALIDREQUEST;
	LeaveCriticalSection(&self->lock);
	return SUCCEEDED(status) ? IMFSinkWriterCallback_OnMarker(self->callback, index, context) : status;
}

static HRESULT for_streams(sink_writer *self, DWORD index, BOOL drop)
{
	const PROPVARIANT nothing = {{{VT_EMPTY}}};
	DWORD at;
	HRESULT status;
	EnterCriticalSection(&self->lock);
	status = ready_for(self, index == every_stream ? 0 : index);
	for (at = 0; SUCCEEDED(status) && at < self->count; ++at)
		if (index == every_stream || index == at)
			status = drop ? IMFStreamSink_Flush(self->streams[at].sink)
				: IMFStreamSink_PlaceMarker(self->streams[at].sink, MFSTREAMSINK_MARKER_ENDOFSEGMENT, &nothing, NULL);
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI sink_segment(IMFSinkWriterEx *self, DWORD index) { return for_streams((sink_writer *)self, index, FALSE); }
static HRESULT WINAPI sink_flush(IMFSinkWriterEx *self, DWORD index) { return for_streams((sink_writer *)self, index, TRUE); }

/* ---- the end ---- */

/* What a sink that finalises in its own time calls when it is through. */
typedef struct {
	IMFAsyncCallback face;
	LONG references;
	HANDLE through;
	IMFAsyncResult *result;
} through_call;

static HRESULT WINAPI through_query(IMFAsyncCallback *self, REFIID iid, void **out)
{
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFAsyncCallback) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFAsyncCallback_AddRef(self);
	return S_OK;
}

static ULONG WINAPI through_reference(IMFAsyncCallback *self) { return (ULONG)InterlockedIncrement(&((through_call *)self)->references); }

static ULONG WINAPI through_release(IMFAsyncCallback *face)
{
	through_call *const self = (through_call *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->result)
			IMFAsyncResult_Release(self->result);
		CloseHandle(self->through);
		LocalFree(self);
	}
	return (ULONG)left;
}

static HRESULT WINAPI through_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }

static HRESULT WINAPI through_invoke(IMFAsyncCallback *face, IMFAsyncResult *result)
{
	through_call *const self = (through_call *)face;
	IMFAsyncResult_AddRef(result);
	self->result = result;
	SetEvent(self->through);
	return S_OK;
}

static IMFAsyncCallbackVtbl through_table = {through_query, through_reference, through_release, through_parameters, through_invoke};

static HRESULT finalize_sink(IMFFinalizableMediaSink *sink)
{
	through_call *const call = LocalAlloc(LPTR, sizeof *call);
	HRESULT status;
	if (!call)
		return E_OUTOFMEMORY;
	call->face.lpVtbl = &through_table;
	call->references = 1;
	if (!(call->through = CreateEventW(NULL, TRUE, FALSE, NULL))) {
		LocalFree(call);
		return E_OUTOFMEMORY;
	}
	if (SUCCEEDED(status = IMFFinalizableMediaSink_BeginFinalize(sink, &call->face, NULL))) {
		WaitForSingleObject(call->through, INFINITE);
		status = IMFFinalizableMediaSink_EndFinalize(sink, call->result);
	}
	IMFAsyncCallback_Release(&call->face);
	return status;
}

static HRESULT finish(sink_writer *self)
{
	IMFFinalizableMediaSink *finalizable;
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (SUCCEEDED(IMFMediaSink_QueryInterface(self->sink, &IID_IMFFinalizableMediaSink, (void **)&finalizable))) {
		status = finalize_sink(finalizable);
		IMFFinalizableMediaSink_Release(finalizable);
	}
	IMFPresentationClock_Stop(self->clock);
	/* The sink stays the program's, which shuts it down. */
	IMFMediaSink_SetPresentationClock(self->sink, NULL);
	LeaveCriticalSection(&self->lock);
	return status;
}

static DWORD WINAPI finish_later(void *argument)
{
	sink_writer *const self = argument;
	IMFSinkWriterCallback_OnFinalize(self->callback, finish(self));
	sink_release(&self->face);
	return 0;
}

static HRESULT WINAPI sink_finalize(IMFSinkWriterEx *face)
{
	sink_writer *const self = (sink_writer *)face;
	HRESULT status = for_streams(self, every_stream, FALSE);
	if (FAILED(status))
		return status;
	EnterCriticalSection(&self->lock);
	status = self->finished ? MF_E_INVALIDREQUEST : self->any_sample ? S_OK : MF_E_SINK_NO_SAMPLES_PROCESSED;
	self->finished = TRUE;
	LeaveCriticalSection(&self->lock);
	if (FAILED(status) || !self->callback)
		return FAILED(status) ? status : finish(self);
	sink_reference(face);
	if (QueueUserWorkItem(finish_later, self, WT_EXECUTELONGFUNCTION))
		return S_OK;
	sink_release(face);
	return HRESULT_FROM_WIN32(GetLastError());
}

/* ---- questions ---- */

static HRESULT WINAPI sink_service(IMFSinkWriterEx *face, DWORD index, REFGUID service, REFIID iid, LPVOID *out)
{
	sink_writer *const self = (sink_writer *)face;
	IMFGetService *services;
	IUnknown *whom;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (index != (DWORD)MF_SINK_WRITER_MEDIASINK && index >= self->count)
		return MF_E_INVALIDSTREAMNUMBER;
	whom = index < self->count ? (IUnknown *)self->streams[index].sink : (IUnknown *)self->sink;
	if (guid_equal(service, &GUID_NULL))
		return IUnknown_QueryInterface(whom, iid, out);
	if (FAILED(IUnknown_QueryInterface(whom, &IID_IMFGetService, (void **)&services)))
		return MF_E_UNSUPPORTED_SERVICE;
	status = IMFGetService_GetService(services, service, iid, out);
	IMFGetService_Release(services);
	return status;
}
