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
