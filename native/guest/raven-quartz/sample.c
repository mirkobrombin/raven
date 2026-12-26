/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the memory allocator and its samples. */
#include "quartz.h"

typedef struct allocator allocator;

typedef struct sample {
	IMediaSample2 face;
	LONG references;
	allocator *owner;
	struct sample *next;
	BYTE *bytes;
	AM_SAMPLE2_PROPERTIES about;
	LONGLONG media_start, media_stop;
	BOOL media_timed;
} sample;

struct allocator {
	IMemAllocator face;
	joint joint;
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE returned;
	ALLOCATOR_PROPERTIES wanted;
	/* The memory of all samples, and the samples nobody has. */
	sample *samples, *unused;
	BYTE *memory;
	LONG made, away;
	/* A decommit is complete once every sample is back. */
	BOOL committed;
};

/* ---- samples ---- */

static sample *of_sample(IMediaSample2 *self) { return CONTAINING_RECORD(self, sample, face); }
static void sample_returns(allocator *self, sample *back);

static HRESULT WINAPI sample_query(IMediaSample2 *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (!same(iid, &IID_IUnknown) && !same(iid, &IID_IMediaSample) && !same(iid, &IID_IMediaSample2)) {
		*out = NULL;
		return E_NOINTERFACE;
	}
	*out = self;
	IMediaSample2_AddRef(self);
	return S_OK;
}

static ULONG WINAPI sample_reference(IMediaSample2 *self) { return InterlockedIncrement(&of_sample(self)->references); }

static ULONG WINAPI sample_release(IMediaSample2 *self)
{
	sample *const mine = of_sample(self);
	const ULONG left = InterlockedDecrement(&mine->references);
	if (!left)
		sample_returns(mine->owner, mine);
	return left;
}

static HRESULT WINAPI sample_pointer(IMediaSample2 *self, BYTE **out)
{
	if (!out)
		return E_POINTER;
	*out = of_sample(self)->bytes;
	return S_OK;
}

static LONG WINAPI sample_size(IMediaSample2 *self) { return of_sample(self)->about.cbBuffer; }

static HRESULT WINAPI sample_get_time(IMediaSample2 *self, REFERENCE_TIME *start, REFERENCE_TIME *stop)
{
	const AM_SAMPLE2_PROPERTIES *const about = &of_sample(self)->about;
	if (!(about->dwSampleFlags & AM_SAMPLE_TIMEVALID))
		return VFW_E_SAMPLE_TIME_NOT_SET;
	*start = about->tStart;
	if (!(about->dwSampleFlags & AM_SAMPLE_STOPVALID)) {
		*stop = about->tStart + 1;
		return VFW_S_NO_STOP_TIME;
	}
	*stop = about->tStop;
	return S_OK;
}

static HRESULT WINAPI sample_set_time(IMediaSample2 *self, REFERENCE_TIME *start, REFERENCE_TIME *stop)
{
	AM_SAMPLE2_PROPERTIES *const about = &of_sample(self)->about;
	about->dwSampleFlags &= ~(AM_SAMPLE_TIMEVALID | AM_SAMPLE_STOPVALID);
	if (start) {
		about->tStart = *start;
		about->dwSampleFlags |= AM_SAMPLE_TIMEVALID;
		if (stop) {
			about->tStop = *stop;
			about->dwSampleFlags |= AM_SAMPLE_STOPVALID;
		}
	}
	return S_OK;
}

static HRESULT flag(IMediaSample2 *self, DWORD bit) { return of_sample(self)->about.dwSampleFlags & bit ? S_OK : S_FALSE; }

static HRESULT set_flag(IMediaSample2 *self, DWORD bit, BOOL on)
{
	AM_SAMPLE2_PROPERTIES *const about = &of_sample(self)->about;
	about->dwSampleFlags = on ? about->dwSampleFlags | bit : about->dwSampleFlags & ~bit;
	return S_OK;
}

static HRESULT WINAPI sample_sync(IMediaSample2 *self) { return flag(self, AM_SAMPLE_SPLICEPOINT); }
static HRESULT WINAPI sample_set_sync(IMediaSample2 *self, BOOL on) { return set_flag(self, AM_SAMPLE_SPLICEPOINT, on); }
static HRESULT WINAPI sample_preroll(IMediaSample2 *self) { return flag(self, AM_SAMPLE_PREROLL); }
static HRESULT WINAPI sample_set_preroll(IMediaSample2 *self, BOOL on) { return set_flag(self, AM_SAMPLE_PREROLL, on); }
static HRESULT WINAPI sample_gap(IMediaSample2 *self) { return flag(self, AM_SAMPLE_DATADISCONTINUITY); }
static HRESULT WINAPI sample_set_gap(IMediaSample2 *self, BOOL on) { return set_flag(self, AM_SAMPLE_DATADISCONTINUITY, on); }
static LONG WINAPI sample_length(IMediaSample2 *self) { return of_sample(self)->about.lActual; }

static HRESULT WINAPI sample_set_length(IMediaSample2 *self, LONG length)
{
	AM_SAMPLE2_PROPERTIES *const about = &of_sample(self)->about;
	if (length < 0 || length > about->cbBuffer)
		return VFW_E_BUFFER_OVERFLOW;
	about->lActual = length;
	return S_OK;
}

static HRESULT WINAPI sample_type(IMediaSample2 *self, AM_MEDIA_TYPE **out)
{
	const AM_SAMPLE2_PROPERTIES *const about = &of_sample(self)->about;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(about->dwSampleFlags & AM_SAMPLE_TYPECHANGED))
		return S_FALSE;
	return (*out = clone_type(about->pMediaType)) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI sample_set_type(IMediaSample2 *self, AM_MEDIA_TYPE *type)
{
	AM_SAMPLE2_PROPERTIES *const about = &of_sample(self)->about;
	delete_type(about->pMediaType);
	about->pMediaType = NULL;
	set_flag(self, AM_SAMPLE_TYPECHANGED, FALSE);
	if (!type)
		return S_OK;
	if (!(about->pMediaType = clone_type(type)))
		return E_OUTOFMEMORY;
	return set_flag(self, AM_SAMPLE_TYPECHANGED, TRUE);
}

static HRESULT WINAPI sample_media_time(IMediaSample2 *self, LONGLONG *start, LONGLONG *stop)
{
	const sample *const mine = of_sample(self);
	if (!mine->media_timed)
		return VFW_E_MEDIA_TIME_NOT_SET;
	*start = mine->media_start;
	*stop = mine->media_stop;
	return S_OK;
}

static HRESULT WINAPI sample_set_media_time(IMediaSample2 *self, LONGLONG *start, LONGLONG *stop)
{
	sample *const mine = of_sample(self);
	mine->media_timed = start && stop;
	if (mine->media_timed) {
		mine->media_start = *start;
		mine->media_stop = *stop;
	}
	return S_OK;
}

static HRESULT WINAPI sample_properties(IMediaSample2 *self, DWORD size, BYTE *out)
{
	if (!out)
		return E_POINTER;
	memcpy(out, &of_sample(self)->about, min(size, sizeof(AM_SAMPLE2_PROPERTIES)));
	return S_OK;
}

static HRESULT WINAPI sample_set_properties(IMediaSample2 *self, DWORD size, const BYTE *given)
{
	sample *const mine = of_sample(self);
	AM_SAMPLE2_PROPERTIES changed = mine->about;
	HRESULT status;
	if (!given)
		return E_POINTER;
	memcpy(&changed, given, min(size, sizeof changed));
	if (changed.lActual < 0 || changed.lActual > mine->about.cbBuffer)
		return VFW_E_BUFFER_OVERFLOW;
	if (size >= FIELD_OFFSET(AM_SAMPLE2_PROPERTIES, cbBuffer) &&
		FAILED(status = sample_set_type(self, changed.dwSampleFlags & AM_SAMPLE_TYPECHANGED ? changed.pMediaType : NULL)))
		return status;
	changed.pMediaType = mine->about.pMediaType;
	changed.cbData = sizeof changed;
	changed.pbBuffer = mine->about.pbBuffer;
	changed.cbBuffer = mine->about.cbBuffer;
	mine->about = changed;
	return S_OK;
}

static IMediaSample2Vtbl sample_table = {sample_query, sample_reference, sample_release, sample_pointer, sample_size, sample_get_time, sample_set_time,
	sample_sync, sample_set_sync, sample_preroll, sample_set_preroll, sample_length, sample_set_length, sample_type, sample_set_type, sample_gap,
	sample_set_gap, sample_media_time, sample_set_media_time, sample_properties, sample_set_properties};

/* ---- the allocator ---- */

static allocator *of_allocator(IMemAllocator *self) { return CONTAINING_RECORD(self, allocator, face); }

static void free_samples(allocator *self)
{
	LONG index;
	for (index = 0; index < self->made; ++index)
		delete_type(self->samples[index].about.pMediaType);
	LocalFree(self->samples);
	if (self->memory)
		VirtualFree(self->memory, 0, MEM_RELEASE);
	self->samples = self->unused = NULL;
	self->memory = NULL;
	self->made = 0;
}

static HRESULT WINAPI allocator_query(IMemAllocator *self, REFIID iid, void **out) { return query_joint(&of_allocator(self)->joint, iid, out); }
static ULONG WINAPI allocator_reference(IMemAllocator *self) { return reference_joint(&of_allocator(self)->joint); }
static ULONG WINAPI allocator_release(IMemAllocator *self) { return release_joint(&of_allocator(self)->joint); }

static HRESULT find_in_allocator(void *owner, REFIID iid, void **out)
{
	allocator *const mine = owner;
	if (!same(iid, &IID_IMemAllocator))
		return E_NOINTERFACE;
	*out = &mine->face;
	return reference_joint(&mine->joint), S_OK;
}

static void destroy_allocator(void *owner)
{
	allocator *const mine = owner;
	free_samples(mine);
	DeleteCriticalSection(&mine->lock);
	LocalFree(mine);
}

/* A sample that is away holds a reference to the allocator. */
static void sample_returns(allocator *self, sample *back)
{
	EnterCriticalSection(&self->lock);
	sample_set_type(&back->face, NULL);
	back->next = self->unused;
	self->unused = back;
	if (!--self->away && !self->committed)
		free_samples(self);
	LeaveCriticalSection(&self->lock);
	WakeConditionVariable(&self->returned);
	IMemAllocator_Release(&self->face);
}

static HRESULT WINAPI allocator_set(IMemAllocator *self, ALLOCATOR_PROPERTIES *wanted, ALLOCATOR_PROPERTIES *actual)
{
	allocator *const mine = of_allocator(self);
	HRESULT status = S_OK;
	if (!wanted || !actual)
		return E_POINTER;
	if (wanted->cbAlign <= 0 || wanted->cbAlign & (wanted->cbAlign - 1))
		return VFW_E_BADALIGN;
	if (wanted->cBuffers < 0 || wanted->cbBuffer < 0 || wanted->cbPrefix < 0)
		return E_INVALIDARG;
	EnterCriticalSection(&mine->lock);
	if (mine->committed)
		status = VFW_E_ALREADY_COMMITTED;
	else if (mine->away)
		status = VFW_E_BUFFERS_OUTSTANDING;
	else
		*actual = mine->wanted = *wanted;
	LeaveCriticalSection(&mine->lock);
	return status;
}

static HRESULT WINAPI allocator_get(IMemAllocator *self, ALLOCATOR_PROPERTIES *out)
{
	allocator *const mine = of_allocator(self);
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&mine->lock);
	*out = mine->wanted;
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}

static HRESULT make_samples(allocator *self)
{
	const ALLOCATOR_PROPERTIES *const wanted = &self->wanted;
	const SIZE_T align = max(wanted->cbAlign, 16), prefix = wanted->cbPrefix, step = (prefix + wanted->cbBuffer + 2 * align - 1) & ~(align - 1);
	LONG index;
	if (!wanted->cBuffers || !wanted->cbBuffer)
		return VFW_E_SIZENOTSET;
	self->samples = LocalAlloc(LPTR, wanted->cBuffers * sizeof *self->samples);
	self->memory = VirtualAlloc(NULL, step * wanted->cBuffers + align, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	if (!self->samples || !self->memory) {
		free_samples(self);
		return E_OUTOFMEMORY;
	}
	self->made = wanted->cBuffers;
	for (index = 0; index < self->made; ++index) {
		sample *const made = &self->samples[index];
		made->face.lpVtbl = &sample_table;
		made->owner = self;
		made->bytes = (BYTE *)(((ULONG_PTR)self->memory + step * index + prefix + align - 1) & ~(ULONG_PTR)(align - 1));
		made->about.cbData = sizeof made->about;
		made->about.pbBuffer = made->bytes;
		made->about.cbBuffer = wanted->cbBuffer;
		made->next = self->unused;
		self->unused = made;
	}
	return S_OK;
}

static HRESULT WINAPI allocator_commit(IMemAllocator *self)
{
	allocator *const mine = of_allocator(self);
	HRESULT status = S_OK;
	EnterCriticalSection(&mine->lock);
	if (!mine->committed && (mine->samples || SUCCEEDED(status = make_samples(mine))))
		mine->committed = TRUE;
	LeaveCriticalSection(&mine->lock);
	return status;
}

static HRESULT WINAPI allocator_decommit(IMemAllocator *self)
{
	allocator *const mine = of_allocator(self);
	EnterCriticalSection(&mine->lock);
	mine->committed = FALSE;
	if (!mine->away)
		free_samples(mine);
	LeaveCriticalSection(&mine->lock);
	WakeAllConditionVariable(&mine->returned);
	return S_OK;
}

static HRESULT WINAPI allocator_give(IMemAllocator *self, IMediaSample **out, REFERENCE_TIME *start, REFERENCE_TIME *stop, DWORD flags)
{
	allocator *const mine = of_allocator(self);
	HRESULT status = S_OK;
	sample *given = NULL;
	(void)start, (void)stop;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&mine->lock);
	while (mine->committed && !mine->unused && !(flags & AM_GBF_NOWAIT))
		SleepConditionVariableCS(&mine->returned, &mine->lock, INFINITE);
	if (!mine->committed)
		status = VFW_E_NOT_COMMITTED;
	else if (!mine->unused)
		status = VFW_E_TIMEOUT;
	else {
		given = mine->unused;
		mine->unused = given->next;
		++mine->away;
		given->references = 1;
		given->about.dwSampleFlags = 0;
		given->about.dwTypeSpecificFlags = 0;
		given->about.lActual = given->about.cbBuffer;
		given->media_timed = FALSE;
		IMemAllocator_AddRef(self);
		*out = (IMediaSample *)&given->face;
	}
	LeaveCriticalSection(&mine->lock);
	return status;
}

/* The sample comes back with its last reference. */
static HRESULT WINAPI allocator_take_back(IMemAllocator *self, IMediaSample *back)
{
	(void)self, (void)back;
	return S_OK;
}

static IMemAllocatorVtbl allocator_table = {allocator_query, allocator_reference, allocator_release, allocator_set, allocator_get, allocator_commit,
	allocator_decommit, allocator_give, allocator_take_back};

HRESULT make_joined_allocator(IUnknown *outer, REFIID iid, void **out)
{
	allocator *const self = LocalAlloc(LPTR, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &allocator_table;
	open_joint(&self->joint, self, outer, find_in_allocator, destroy_allocator);
	self->wanted.cbAlign = 1;
	InitializeCriticalSection(&self->lock);
	InitializeConditionVariable(&self->returned);
	return hand_out(&self->joint, iid, out);
}

HRESULT make_allocator(IMemAllocator **out) { return make_joined_allocator(NULL, &IID_IMemAllocator, (void **)out); }
