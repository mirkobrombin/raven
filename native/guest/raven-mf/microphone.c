/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the media source over an audio capture endpoint. It is live, with one stream of sound in the endpoint's own format. */
#include "mf.h"
#include <audioclient.h>

/* How much sound the endpoint keeps while nobody asks for it: one second. */
enum { KEPT = 10000000 };

typedef struct request {
	struct request *next;
	IUnknown *token;
} request;

typedef struct {
	IMFMediaSource face;
	IMFMediaStream stream;
	LONG references;
	CRITICAL_SECTION lock;
	IMFMediaEventQueue *events, *stream_events;
	IMFStreamDescriptor *descriptor;
	IAudioClient *client;
	IAudioCaptureClient *capture;
	/* Set by the endpoint when it has sound, and by whoever asks for some. */
	HANDLE news, thread;
	DWORD rate, block;
	request *first, *last;
	enum { STOPPED, STARTED, PAUSED, SHUT } state;
	BOOL announced;
	volatile LONG leaving;
} microphone;

static microphone *of_source(IMFMediaSource *self) { return CONTAINING_RECORD(self, microphone, face); }
static microphone *of_stream(IMFMediaStream *self) { return CONTAINING_RECORD(self, microphone, stream); }

/* ---- the sound ---- */

static HRESULT make_sample(microphone *self, const BYTE *bytes, UINT32 frames, DWORD flags, UINT64 time, IMFSample **out)
{
	const DWORD size = frames * self->block;
	IMFMediaBuffer *buffer;
	BYTE *room;
	HRESULT status = MFCreateMemoryBuffer(size, &buffer);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = IMFMediaBuffer_Lock(buffer, &room, NULL, NULL))) {
		if (flags & AUDCLNT_BUFFERFLAGS_SILENT)
			memset(room, 0, size);
		else
			memcpy(room, bytes, size);
		IMFMediaBuffer_Unlock(buffer);
		IMFMediaBuffer_SetCurrentLength(buffer, size);
		if (SUCCEEDED(status = MFCreateSample(out))) {
			IMFSample_AddBuffer(*out, buffer);
			IMFSample_SetSampleTime(*out, (LONGLONG)time);
			IMFSample_SetSampleDuration(*out, (LONGLONG)frames * 10000000 / self->rate);
			if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)
				IMFSample_SetUINT32(*out, &MFSampleExtension_Discontinuity, TRUE);
		}
	}
	IMFMediaBuffer_Release(buffer);
	return status;
}

/* Takes the oldest request out of the list; the caller owns its token. */
static IUnknown *take_request(microphone *self)
{
	request *const item = self->first;
	IUnknown *const token = item->token;
	if (!(self->first = item->next))
		self->last = NULL;
	LocalFree(item);
	return token;
}

static void forget_requests(microphone *self)
{
	while (self->first) {
		IUnknown *const token = take_request(self);
		if (token)
			IUnknown_Release(token);
	}
}

/* Answers one request with the next packet; FALSE when there is no request or no sound. */
static BOOL answer(microphone *self)
{
	IMFSample *sample = NULL;
	IUnknown *token;
	BYTE *bytes;
	UINT32 frames;
	DWORD flags;
	UINT64 time;
	HRESULT status;
	if (self->state != STARTED || !self->first)
		return FALSE;
	if ((status = IAudioCaptureClient_GetBuffer(self->capture, &bytes, &frames, &flags, NULL, &time)) == AUDCLNT_S_BUFFER_EMPTY)
		return FALSE;
	if (SUCCEEDED(status)) {
		status = make_sample(self, bytes, frames, flags, time, &sample);
		IAudioCaptureClient_ReleaseBuffer(self->capture, frames);
	}
	if (FAILED(status)) {
		forget_requests(self);
		IMFMediaEventQueue_QueueEventParamVar(self->events, MEError, &GUID_NULL, status, NULL);
		return FALSE;
	}
	token = take_request(self);
	if (token) {
		IMFSample_SetUnknown(sample, &MFSampleExtension_Token, token);
		IUnknown_Release(token);
	}
	IMFMediaEventQueue_QueueEventParamUnk(self->stream_events, MEMediaSample, &GUID_NULL, S_OK, (IUnknown *)sample);
	IMFSample_Release(sample);
	return TRUE;
}

static DWORD WINAPI listen(void *argument)
{
	microphone *const self = argument;
	const BOOL entered = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
	while (!self->leaving) {
		EnterCriticalSection(&self->lock);
		while (answer(self))
			;
		LeaveCriticalSection(&self->lock);
		WaitForSingleObject(self->news, INFINITE);
	}
	if (entered)
		CoUninitialize();
	return 0;
}

/* ---- the source ---- */

static HRESULT WINAPI source_query(IMFMediaSource *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFMediaEventGenerator) || same(iid, &IID_IMFMediaSource) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFMediaSource_AddRef(self);
	return S_OK;
}

static ULONG WINAPI source_reference(IMFMediaSource *self) { return (ULONG)InterlockedIncrement(&of_source(self)->references); }

static HRESULT WINAPI source_shutdown(IMFMediaSource *face)
{
	microphone *const self = of_source(face);
	BOOL was_shut;
	EnterCriticalSection(&self->lock);
	was_shut = self->state == SHUT;
	self->state = SHUT;
	LeaveCriticalSection(&self->lock);
	if (was_shut)
		return MF_E_SHUTDOWN;
	InterlockedExchange(&self->leaving, 1);
	SetEvent(self->news);
	if (self->thread) {
		WaitForSingleObject(self->thread, INFINITE);
		CloseHandle(self->thread);
		self->thread = NULL;
	}
	if (self->client)
		IAudioClient_Stop(self->client);
	forget_requests(self);
	if (self->events)
		IMFMediaEventQueue_Shutdown(self->events);
	if (self->stream_events)
		IMFMediaEventQueue_Shutdown(self->stream_events);
	return S_OK;
}

static ULONG WINAPI source_release(IMFMediaSource *face)
{
	microphone *const self = of_source(face);
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return (ULONG)left;
	source_shutdown(face);
	if (self->capture)
		IAudioCaptureClient_Release(self->capture);
	if (self->client)
		IAudioClient_Release(self->client);
	if (self->descriptor)
		IMFStreamDescriptor_Release(self->descriptor);
	if (self->events)
		IMFMediaEventQueue_Release(self->events);
	if (self->stream_events)
		IMFMediaEventQueue_Release(self->stream_events);
	if (self->news)
		CloseHandle(self->news);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
	return 0;
}

static HRESULT WINAPI source_get_event(IMFMediaSource *self, DWORD flags, IMFMediaEvent **out)
{
	return IMFMediaEventQueue_GetEvent(of_source(self)->events, flags, out);
}

static HRESULT WINAPI source_begin_event(IMFMediaSource *self, IMFAsyncCallback *callback, IUnknown *state)
{
	return IMFMediaEventQueue_BeginGetEvent(of_source(self)->events, callback, state);
}

static HRESULT WINAPI source_end_event(IMFMediaSource *self, IMFAsyncResult *result, IMFMediaEvent **out)
{
	return IMFMediaEventQueue_EndGetEvent(of_source(self)->events, result, out);
}

static HRESULT WINAPI source_queue_event(IMFMediaSource *self, MediaEventType type, REFGUID extended, HRESULT code, const PROPVARIANT *value)
{
	return IMFMediaEventQueue_QueueEventParamVar(of_source(self)->events, type, extended, code, value);
}

static HRESULT WINAPI source_characteristics(IMFMediaSource *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = MFMEDIASOURCE_IS_LIVE | MFMEDIASOURCE_CAN_PAUSE;
	return of_source(self)->state == SHUT ? MF_E_SHUTDOWN : S_OK;
}

static HRESULT WINAPI source_present(IMFMediaSource *self, IMFPresentationDescriptor **out)
{
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (of_source(self)->state == SHUT)
		return MF_E_SHUTDOWN;
	if (SUCCEEDED(status = MFCreatePresentationDescriptor(1, &of_source(self)->descriptor, out)))
		IMFPresentationDescriptor_SelectStream(*out, 0);
	return status;
}

static HRESULT start(microphone *self, IMFPresentationDescriptor *wanted, const PROPVARIANT *position)
{
	IMFStreamDescriptor *descriptor;
	WINBOOL selected;
	HRESULT status;
	if (self->state == SHUT)
		return MF_E_SHUTDOWN;
	/* What is heard now is all there is. */
	if (position->vt != VT_EMPTY && (position->vt != VT_I8 || position->hVal.QuadPart))
		return MF_E_UNSUPPORTED_TIME_FORMAT;
	if (FAILED(status = IMFPresentationDescriptor_GetStreamDescriptorByIndex(wanted, 0, &selected, &descriptor)))
		return status;
	IMFStreamDescriptor_Release(descriptor);
	if (descriptor != self->descriptor)
		return E_INVALIDARG;
	if (selected && self->state != STARTED && FAILED(status = IAudioClient_Start(self->client)))
		return status;
	self->state = STARTED;
	if (selected)
		IMFMediaEventQueue_QueueEventParamUnk(self->events, self->announced ? MEUpdatedStream : MENewStream, &GUID_NULL, S_OK, (IUnknown *)&self->stream);
	self->announced |= selected;
	IMFMediaEventQueue_QueueEventParamVar(self->events, MESourceStarted, &GUID_NULL, S_OK, position);
	if (selected)
		IMFMediaEventQueue_QueueEventParamVar(self->stream_events, MEStreamStarted, &GUID_NULL, S_OK, position);
	SetEvent(self->news);
	return S_OK;
}

static HRESULT WINAPI source_start(IMFMediaSource *face, IMFPresentationDescriptor *wanted, const GUID *format, const PROPVARIANT *position)
{
	microphone *const self = of_source(face);
	HRESULT status;
	if (!wanted || !position)
		return E_INVALIDARG;
	if (format && !same(format, &GUID_NULL))
		return MF_E_UNSUPPORTED_TIME_FORMAT;
	EnterCriticalSection(&self->lock);
	status = start(self, wanted, position);
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT halt(microphone *self, int state, MediaEventType said, MediaEventType stream_said)
{
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (self->state == SHUT)
		status = MF_E_SHUTDOWN;
	else if (state == PAUSED && self->state != STARTED)
		status = MF_E_INVALID_STATE_TRANSITION;
	if (SUCCEEDED(status)) {
		IAudioClient_Stop(self->client);
		if (state == STOPPED) {
			IAudioClient_Reset(self->client);
			forget_requests(self);
		}
		self->state = state;
		IMFMediaEventQueue_QueueEventParamVar(self->stream_events, stream_said, &GUID_NULL, S_OK, NULL);
		IMFMediaEventQueue_QueueEventParamVar(self->events, said, &GUID_NULL, S_OK, NULL);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI source_stop(IMFMediaSource *self) { return halt(of_source(self), STOPPED, MESourceStopped, MEStreamStopped); }
static HRESULT WINAPI source_pause(IMFMediaSource *self) { return halt(of_source(self), PAUSED, MESourcePaused, MEStreamPaused); }

static IMFMediaSourceVtbl source_table = {
	source_query, source_reference, source_release, source_get_event, source_begin_event, source_end_event, source_queue_event, source_characteristics,
	source_present, source_start, source_stop, source_pause, source_shutdown
};

/* ---- its stream, which lives as long as the source ---- */

static HRESULT WINAPI stream_query(IMFMediaStream *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFMediaEventGenerator) || same(iid, &IID_IMFMediaStream) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFMediaStream_AddRef(self);
	return S_OK;
}

static ULONG WINAPI stream_reference(IMFMediaStream *self) { return source_reference(&of_stream(self)->face); }
static ULONG WINAPI stream_release(IMFMediaStream *self) { return source_release(&of_stream(self)->face); }

static HRESULT WINAPI stream_get_event(IMFMediaStream *self, DWORD flags, IMFMediaEvent **out)
{
	return IMFMediaEventQueue_GetEvent(of_stream(self)->stream_events, flags, out);
}

static HRESULT WINAPI stream_begin_event(IMFMediaStream *self, IMFAsyncCallback *callback, IUnknown *state)
{
	return IMFMediaEventQueue_BeginGetEvent(of_stream(self)->stream_events, callback, state);
}

static HRESULT WINAPI stream_end_event(IMFMediaStream *self, IMFAsyncResult *result, IMFMediaEvent **out)
{
	return IMFMediaEventQueue_EndGetEvent(of_stream(self)->stream_events, result, out);
}

static HRESULT WINAPI stream_queue_event(IMFMediaStream *self, MediaEventType type, REFGUID extended, HRESULT code, const PROPVARIANT *value)
{
	return IMFMediaEventQueue_QueueEventParamVar(of_stream(self)->stream_events, type, extended, code, value);
}

static HRESULT WINAPI stream_source(IMFMediaStream *self, IMFMediaSource **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (of_stream(self)->state == SHUT)
		return MF_E_SHUTDOWN;
	*out = &of_stream(self)->face;
	IMFMediaSource_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI stream_about(IMFMediaStream *self, IMFStreamDescriptor **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (of_stream(self)->state == SHUT)
		return MF_E_SHUTDOWN;
	*out = of_stream(self)->descriptor;
	IMFStreamDescriptor_AddRef(*out);
	return S_OK;
}

static HRESULT add_request(microphone *self, IUnknown *token)
{
	request *item;
	if (self->state == SHUT)
		return MF_E_SHUTDOWN;
	if (self->state == STOPPED)
		return MF_E_INVALIDREQUEST;
	if (!(item = LocalAlloc(LPTR, sizeof *item)))
		return E_OUTOFMEMORY;
	if ((item->token = token))
		IUnknown_AddRef(token);
	if (self->last)
		self->last->next = item;
	else
		self->first = item;
	self->last = item;
	SetEvent(self->news);
	return S_OK;
}

static HRESULT WINAPI stream_request(IMFMediaStream *face, IUnknown *token)
{
	microphone *const self = of_stream(face);
	HRESULT status;
	EnterCriticalSection(&self->lock);
	status = add_request(self, token);
	LeaveCriticalSection(&self->lock);
	return status;
}

static IMFMediaStreamVtbl stream_table = {
	stream_query, stream_reference, stream_release, stream_get_event, stream_begin_event, stream_end_event, stream_queue_event, stream_source, stream_about,
	stream_request
};

/* ---- opening ---- */

static HRESULT describe(microphone *self, const WAVEFORMATEX *format)
{
	IMFMediaTypeHandler *handler;
	IMFMediaType *type;
	HRESULT status = MFCreateMediaType(&type);
	if (FAILED(status))
		return status;
	self->rate = format->nSamplesPerSec;
	self->block = format->nBlockAlign;
	if (SUCCEEDED(status = MFInitMediaTypeFromWaveFormatEx(type, format, sizeof *format + format->cbSize)) &&
		SUCCEEDED(status = MFCreateStreamDescriptor(0, 1, &type, &self->descriptor)) &&
		SUCCEEDED(status = IMFStreamDescriptor_GetMediaTypeHandler(self->descriptor, &handler))) {
		status = IMFMediaTypeHandler_SetCurrentMediaType(handler, type);
		IMFMediaTypeHandler_Release(handler);
	}
	IMFMediaType_Release(type);
	return status;
}

static HRESULT open_client(microphone *self, IMMDevice *device)
{
	WAVEFORMATEX *format;
	HRESULT status = IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_INPROC_SERVER, NULL, (void **)&self->client);
	if (FAILED(status) || FAILED(status = IAudioClient_GetMixFormat(self->client, &format)))
		return status;
	if (SUCCEEDED(status = describe(self, format)) &&
		SUCCEEDED(status = IAudioClient_Initialize(self->client, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, KEPT, 0, format, NULL)) &&
		SUCCEEDED(status = IAudioClient_SetEventHandle(self->client, self->news)))
		status = IAudioClient_GetService(self->client, &IID_IAudioCaptureClient, (void **)&self->capture);
	CoTaskMemFree(format);
	return status;
}

HRESULT open_microphone(IMMDevice *device, IMFMediaSource **out)
{
	microphone *const self = LocalAlloc(LPTR, sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &source_table;
	self->stream.lpVtbl = &stream_table;
	self->references = 1;
	InitializeCriticalSection(&self->lock);
	self->news = CreateEventW(NULL, FALSE, FALSE, NULL);
	status = self->news ? MFCreateEventQueue(&self->events) : E_OUTOFMEMORY;
	if (SUCCEEDED(status))
		status = MFCreateEventQueue(&self->stream_events);
	if (SUCCEEDED(status))
		status = open_client(self, device);
	if (SUCCEEDED(status) && !(self->thread = CreateThread(NULL, 0, listen, self, 0, NULL)))
		status = HRESULT_FROM_WIN32(GetLastError());
	if (FAILED(status)) {
		source_release(&self->face);
		return status;
	}
	*out = &self->face;
	return S_OK;
}
