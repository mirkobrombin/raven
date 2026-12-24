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

FACE_OF(video_sample, IMFTrackedSample, tracked, query)

static HRESULT WINAPI tracked_set(IMFTrackedSample *face, IMFAsyncCallback *tracker, IUnknown *state)
{
	video_sample *const self = of_tracked(face);
	HRESULT status = S_OK;
	if (!tracker)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if (self->tracker)
		status = MF_E_NOTACCEPTING;
	else {
		self->tracker = tracker;
		IMFAsyncCallback_AddRef(tracker);
		if ((self->state = state))
			IUnknown_AddRef(state);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static IMFTrackedSampleVtbl tracked_table = {tracked_query, tracked_reference, tracked_release, tracked_set};

FACE_OF(video_sample, IMFDesiredSample, desired, query)

static HRESULT WINAPI desired_get(IMFDesiredSample *face, LONGLONG *time, LONGLONG *duration)
{
	video_sample *const self = of_desired(face);
	HRESULT status = MF_E_NOT_AVAILABLE;
	if (!time || !duration)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if (self->wanted) {
		*time = self->time;
		*duration = self->duration;
		status = S_OK;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static void want(video_sample *self, BOOL wanted, LONGLONG time, LONGLONG duration)
{
	EnterCriticalSection(&self->lock);
	self->wanted = wanted;
	self->time = time;
	self->duration = duration;
	LeaveCriticalSection(&self->lock);
}

static void WINAPI desired_set(IMFDesiredSample *self, LONGLONG time, LONGLONG duration) { want(of_desired(self), TRUE, time, duration); }
static void WINAPI desired_clear(IMFDesiredSample *self) { want(of_desired(self), FALSE, 0, 0); }

static IMFDesiredSampleVtbl desired_table = {desired_query, desired_reference, desired_release, desired_get, desired_set, desired_clear};

/* The buffer may be NULL. */
static HRESULT make_sample(IMFMediaBuffer *buffer, IMFSample **out)
{
	video_sample *const self = LocalAlloc(LPTR, sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	if (FAILED(status = MFCreateSample(&self->inner))) {
		LocalFree(self);
		return status;
	}
	if ((buffer && FAILED(status = IMFSample_AddBuffer(self->inner, buffer))) ||
		FAILED(status = IMFSample_QueryInterface(self->inner, &IID_IMFAttributes, (void **)&self->attributes))) {
		IMFSample_Release(self->inner);
		LocalFree(self);
		return status;
	}
	self->face.lpVtbl = &face_table;
	self->tracked.lpVtbl = &tracked_table;
	self->desired.lpVtbl = &desired_table;
	self->references = 1;
	InitializeCriticalSection(&self->lock);
	*out = &self->face;
	return S_OK;
}

EXPORT HRESULT WINAPI MFCreateVideoSampleFromSurface(IUnknown *surface, IMFSample **out)
{
	IMFMediaBuffer *buffer = NULL;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (surface && FAILED(status = MFCreateDXSurfaceBuffer(&IID_IDirect3DSurface9, surface, FALSE, &buffer)))
		return status;
	status = make_sample(buffer, out);
	if (buffer)
		IMFMediaBuffer_Release(buffer);
	return status;
}

/* ---- the allocator ---- */

typedef struct {
	IMFVideoSampleAllocator allocator;
	IMFVideoSampleAllocatorCallback notices;
	/* Called when a sample comes back. */
	IMFAsyncCallback back;
	LONG references;
	CRITICAL_SECTION lock;
	IMFVideoSampleAllocatorNotify *listener;
	/* The free samples lie at the start; a sample out belongs to its user until it comes back in the same round. */
	IMFSample **samples;
	DWORD count, free;
	/* Told apart by the state that a sample carries, so that one from before a new start is let go. */
	IUnknown *round;
} allocator;

#define reference reference_allocator
#define release release_allocator
#define query query_allocator

static ULONG reference(allocator *self) { return (ULONG)InterlockedIncrement(&self->references); }

static void forget(allocator *self)
{
	while (self->free) {
		--self->free;
		IMFSample_Release(self->samples[self->free]);
	}
	LocalFree(self->samples);
	self->samples = NULL;
	self->count = 0;
	if (self->round)
		IUnknown_Release(self->round);
	self->round = NULL;
}

static ULONG release(allocator *self)
{
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return (ULONG)left;
	forget(self);
	if (self->listener)
		IMFVideoSampleAllocatorNotify_Release(self->listener);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
	return 0;
}

static HRESULT query(allocator *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFVideoSampleAllocator) ? (void *)&self->allocator :
		same(iid, &IID_IMFVideoSampleAllocatorCallback) ? (void *)&self->notices : same(iid, &IID_IMFAsyncCallback) ? (void *)&self->back : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference(self);
	return S_OK;
}

FACE_OF(allocator, IMFVideoSampleAllocator, allocator, query)

/* The samples lie in system memory, which every part of the library takes; surfaces of a device are not made. */
static HRESULT WINAPI allocator_set_manager(IMFVideoSampleAllocator *self, IUnknown *manager) { return manager ? E_NOTIMPL : S_OK; }

static HRESULT WINAPI allocator_end(IMFVideoSampleAllocator *face)
{
	allocator *const self = of_allocator(face);
	EnterCriticalSection(&self->lock);
	forget(self);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static HRESULT make_all(allocator *self, DWORD count, const GUID *subtype, UINT64 size)
{
	IMFAttributes *round;
	HRESULT status;
	if (!(self->samples = LocalAlloc(LPTR, count * sizeof *self->samples)))
		return E_OUTOFMEMORY;
	if (FAILED(status = MFCreateAttributes(&round, 0)))
		return status;
	self->round = (IUnknown *)round;
	self->count = count;
	while (self->free < count) {
		IMFMediaBuffer *buffer;
		if (FAILED(status = MFCreate2DMediaBuffer((DWORD)(size >> 32), (DWORD)size, subtype->Data1, FALSE, &buffer)))
			return status;
		status = make_sample(buffer, self->samples + self->free);
		IMFMediaBuffer_Release(buffer);
		if (FAILED(status))
			return status;
		++self->free;
	}
	return S_OK;
}

static HRESULT WINAPI allocator_begin(IMFVideoSampleAllocator *face, DWORD count, IMFMediaType *type)
{
	allocator *const self = of_allocator(face);
	GUID subtype;
	UINT64 size;
	HRESULT status;
	if (!type)
		return E_POINTER;
	if (!count)
		count = 1;
	if (count > 1024)
		return E_INVALIDARG;
	if (FAILED(IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &subtype)) || FAILED(IMFMediaType_GetUINT64(type, &MF_MT_FRAME_SIZE, &size)))
		return MF_E_INVALIDMEDIATYPE;
	EnterCriticalSection(&self->lock);
	forget(self);
	if (FAILED(status = make_all(self, count, &subtype, size)))
		forget(self);
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI allocator_give(IMFVideoSampleAllocator *face, IMFSample **out)
{
	allocator *const self = of_allocator(face);
	IMFTrackedSample *tracked;
	HRESULT status = S_OK;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&self->lock);
	if (!self->samples)
		status = MF_E_NOT_INITIALIZED;
	else if (!self->free)
		status = MF_E_SAMPLEALLOCATOR_EMPTY;
	else if (SUCCEEDED(status = IMFSample_QueryInterface(self->samples[self->free - 1], &IID_IMFTrackedSample, (void **)&tracked))) {
		status = IMFTrackedSample_SetAllocator(tracked, &self->back, self->round);
		IMFTrackedSample_Release(tracked);
		if (SUCCEEDED(status)) {
			--self->free;
			*out = self->samples[self->free];
		}
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static IMFVideoSampleAllocatorVtbl allocator_table = {
	allocator_query, allocator_reference, allocator_release, allocator_set_manager, allocator_end, allocator_begin, allocator_give
};

FACE_OF(allocator, IMFVideoSampleAllocatorCallback, notices, query)

static HRESULT WINAPI notices_set(IMFVideoSampleAllocatorCallback *face, IMFVideoSampleAllocatorNotify *listener)
{
	allocator *const self = of_notices(face);
	IMFVideoSampleAllocatorNotify *old;
	EnterCriticalSection(&self->lock);
	old = self->listener;
	if ((self->listener = listener))
		IMFVideoSampleAllocatorNotify_AddRef(listener);
	LeaveCriticalSection(&self->lock);
	if (old)
		IMFVideoSampleAllocatorNotify_Release(old);
	return S_OK;
}

static HRESULT WINAPI notices_count(IMFVideoSampleAllocatorCallback *face, LONG *out)
{
	allocator *const self = of_notices(face);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	*out = (LONG)self->free;
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static IMFVideoSampleAllocatorCallbackVtbl notices_table = {notices_query, notices_reference, notices_release, notices_set, notices_count};

FACE_OF(allocator, IMFAsyncCallback, back, query)

static HRESULT WINAPI back_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }

static HRESULT WINAPI back_invoke(IMFAsyncCallback *face, IMFAsyncResult *result)
{
	allocator *const self = of_back(face);
	IMFVideoSampleAllocatorNotify *listener;
	IUnknown *object, *round = NULL;
	HRESULT status;
	if (FAILED(status = IMFAsyncResult_GetObject(result, &object)))
		return status;
	IMFAsyncResult_GetState(result, &round);
	EnterCriticalSection(&self->lock);
	if (round && round == self->round && self->free < self->count) {
		self->samples[self->free++] = (IMFSample *)object;
		object = NULL;
	}
	if ((listener = self->listener))
		IMFVideoSampleAllocatorNotify_AddRef(listener);
	LeaveCriticalSection(&self->lock);
	if (object)
		IUnknown_Release(object);
	if (round)
		IUnknown_Release(round);
	if (listener) {
		IMFVideoSampleAllocatorNotify_NotifyRelease(listener);
		IMFVideoSampleAllocatorNotify_Release(listener);
	}
	return S_OK;
}

static IMFAsyncCallbackVtbl back_table = {back_query, back_reference, back_release, back_parameters, back_invoke};

EXPORT HRESULT WINAPI MFCreateVideoSampleAllocator(REFIID iid, void **out)
{
	allocator *self;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(self = LocalAlloc(LPTR, sizeof *self)))
		return E_OUTOFMEMORY;
	self->allocator.lpVtbl = &allocator_table;
	self->notices.lpVtbl = &notices_table;
	self->back.lpVtbl = &back_table;
	self->references = 1;
	InitializeCriticalSection(&self->lock);
	status = query(self, iid, out);
	release(self);
	return status;
}
