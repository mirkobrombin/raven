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
	LONG references;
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
