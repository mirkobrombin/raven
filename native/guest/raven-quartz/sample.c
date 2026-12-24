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
