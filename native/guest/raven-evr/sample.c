/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven evr component: samples of video that tell when nobody uses them any more and at what time they are wanted, and the allocator that
 * hands such samples out again and again. */
#include "evr.h"

/* The sample of mfplat.dll does the work; this adds the two other interfaces. */
typedef struct {
	IMFSample face;
	IMFTrackedSample tracked;
	IMFDesiredSample desired;
	LONG references;
	/* The same object by its two interfaces. */
	IMFSample *inner;
	IMFAttributes *attributes;
	CRITICAL_SECTION lock;
	IMFAsyncCallback *tracker;
	IUnknown *state;
	BOOL wanted;
	LONGLONG time, duration;
} video_sample;

static ULONG reference(video_sample *self) { return (ULONG)InterlockedIncrement(&self->references); }

/* Hands the sample to who follows it, when somebody does. */
static BOOL hand_back(video_sample *self)
{
	IMFAsyncCallback *const tracker = self->tracker;
	IUnknown *const state = self->state;
	IMFAsyncResult *result;
	if (!tracker)
		return FALSE;
	self->tracker = NULL;
	self->state = NULL;
	self->references = 1;
	if (SUCCEEDED(MFCreateAsyncResult((IUnknown *)&self->face, tracker, state, &result))) {
		MFInvokeCallback(result);
		IMFAsyncResult_Release(result);
	}
	IMFAsyncCallback_Release(tracker);
	if (state)
		IUnknown_Release(state);
	return TRUE;
}

static ULONG release(video_sample *self)
{
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return (ULONG)left;
	if (hand_back(self))
		return release(self);
	IMFAttributes_Release(self->attributes);
	IMFSample_Release(self->inner);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
	return 0;
}

static HRESULT query(video_sample *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFAttributes) || same(iid, &IID_IMFSample) ? (void *)&self->face :
		same(iid, &IID_IMFTrackedSample) ? (void *)&self->tracked : same(iid, &IID_IMFDesiredSample) ? (void *)&self->desired : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference(self);
	return S_OK;
}

FACE_OF(video_sample, IMFSample, face, query)
FORWARD_ATTRIBUTES(face, IMFSample, video_sample)

#define PASS(name, parameters, ...) \
static HRESULT WINAPI face_##name parameters { return IMFSample_##name(of_face(self)->inner __VA_OPT__(,) __VA_ARGS__); }
PASS(GetSampleFlags, (IMFSample *self, DWORD *flags), flags)
PASS(SetSampleFlags, (IMFSample *self, DWORD flags), flags)
PASS(GetSampleTime, (IMFSample *self, LONGLONG *time), time)
PASS(SetSampleTime, (IMFSample *self, LONGLONG time), time)
PASS(GetSampleDuration, (IMFSample *self, LONGLONG *duration), duration)
PASS(SetSampleDuration, (IMFSample *self, LONGLONG duration), duration)
PASS(GetBufferCount, (IMFSample *self, DWORD *count), count)
PASS(GetBufferByIndex, (IMFSample *self, DWORD index, IMFMediaBuffer **buffer), index, buffer)
PASS(ConvertToContiguousBuffer, (IMFSample *self, IMFMediaBuffer **buffer), buffer)
PASS(AddBuffer, (IMFSample *self, IMFMediaBuffer *buffer), buffer)
PASS(RemoveBufferByIndex, (IMFSample *self, DWORD index), index)
PASS(RemoveAllBuffers, (IMFSample *self))
PASS(GetTotalLength, (IMFSample *self, DWORD *length), length)
PASS(CopyToBuffer, (IMFSample *self, IMFMediaBuffer *buffer), buffer)

static IMFSampleVtbl face_table = {
	face_query, face_reference, face_release, ATTRIBUTE_METHODS(face), face_GetSampleFlags, face_SetSampleFlags, face_GetSampleTime, face_SetSampleTime,
	face_GetSampleDuration, face_SetSampleDuration, face_GetBufferCount, face_GetBufferByIndex, face_ConvertToContiguousBuffer, face_AddBuffer,
	face_RemoveBufferByIndex, face_RemoveAllBuffers, face_GetTotalLength, face_CopyToBuffer
};
