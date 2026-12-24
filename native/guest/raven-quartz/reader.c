/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter that reads a file, for whichever filter splits it. */
#include "quartz.h"

/* A read that is done and waits to be asked after. */
typedef struct done {
	struct done *next;
	IMediaSample *sample;
	DWORD_PTR user;
	HRESULT status;
} done;

typedef struct {
	filter filter;
	IFileSourceFilter source;
	HANDLE file;
	WCHAR *path;
	LONGLONG size;
	AM_MEDIA_TYPE type;
} reader;

typedef struct {
	pin pin;
	IAsyncReader face;
	CRITICAL_SECTION lock;
	HANDLE news;
	done *first;
	volatile LONG flushing;
} reader_pin;

/* ---- reading ---- */

static reader *reader_of(reader_pin *self) { return (reader *)self->pin.owner; }
static HRESULT query_reader_pin(reader_pin *self, REFIID iid, void **out) { return query_pin(&self->pin, iid, out); }
static ULONG reference_reader_pin(reader_pin *self) { return reference_filter(self->pin.owner); }
static ULONG release_reader_pin(reader_pin *self) { return release_filter(self->pin.owner); }

FACE_OF(reader_pin, IAsyncReader, face, query_reader_pin, reference_reader_pin, release_reader_pin)

/* S_FALSE when the file ends before. */
static HRESULT read_at(reader_pin *self, LONGLONG at, LONG length, BYTE *to, LONG *got)
{
	OVERLAPPED place = {0};
	DWORD count = 0;
	*got = 0;
	if (at < 0 || length < 0)
		return E_INVALIDARG;
	if (self->flushing)
		return VFW_E_WRONG_STATE;
	place.Offset = (DWORD)at;
	place.OffsetHigh = (DWORD)(at >> 32);
	if (length && !ReadFile(reader_of(self)->file, to, length, &count, &place) && GetLastError() != ERROR_HANDLE_EOF)
		return HRESULT_FROM_WIN32(GetLastError());
	*got = count;
	return (LONG)count == length ? S_OK : S_FALSE;
}

/* The place and length of a read are the times of its sample. */
static HRESULT read_into(reader_pin *self, IMediaSample *sample)
{
	REFERENCE_TIME start, stop;
	BYTE *bytes;
	LONG got, length;
	HRESULT status = IMediaSample_GetTime(sample, &start, &stop);
	if (FAILED(status) || FAILED(status = IMediaSample_GetPointer(sample, &bytes)))
		return status;
	start /= 10000000;
	length = (LONG)min(stop / 10000000 - start, IMediaSample_GetSize(sample));
	if (FAILED(status = read_at(self, start, length, bytes, &got)))
		return status;
	IMediaSample_SetActualDataLength(sample, got);
	if (status == S_FALSE) {
		stop = (start + got) * 10000000;
		start *= 10000000;
		IMediaSample_SetTime(sample, &start, &stop);
	}
	return status;
}

static HRESULT WINAPI face_allocator(IAsyncReader *self, IMemAllocator *offered, ALLOCATOR_PROPERTIES *wanted, IMemAllocator **out)
{
	ALLOCATOR_PROPERTIES asked, actual;
	IMemAllocator *used = offered;
	HRESULT status = S_OK;
	(void)self;
	if (!wanted || !out)
		return E_POINTER;
	*out = NULL;
	asked = *wanted;
	if (!asked.cbAlign)
		asked.cbAlign = 1;
	if (used)
		IMemAllocator_AddRef(used);
	else if (FAILED(status = make_allocator(&used)))
		return status;
	if (SUCCEEDED(status = IMemAllocator_SetProperties(used, &asked, &actual))) {
		*wanted = actual;
		*out = used;
		return S_OK;
	}
	IMemAllocator_Release(used);
	return status;
}

static HRESULT WINAPI face_request(IAsyncReader *self, IMediaSample *sample, DWORD_PTR user)
{
	reader_pin *const mine = of_face(self);
	done *made, **last;
	if (!sample)
		return E_POINTER;
	if (mine->flushing)
		return VFW_E_WRONG_STATE;
	if (!(made = LocalAlloc(LPTR, sizeof *made)))
		return E_OUTOFMEMORY;
	made->sample = sample;
	made->user = user;
	made->status = read_into(mine, sample);
	EnterCriticalSection(&mine->lock);
	for (last = &mine->first; *last; last = &(*last)->next)
		;
	*last = made;
	LeaveCriticalSection(&mine->lock);
	SetEvent(mine->news);
	return S_OK;
}

static HRESULT WINAPI face_wait(IAsyncReader *self, DWORD timeout, IMediaSample **sample, DWORD_PTR *user)
{
	reader_pin *const mine = of_face(self);
	const DWORD started = GetTickCount();
	if (!sample || !user)
		return E_POINTER;
	*sample = NULL;
	*user = 0;
	for (;;) {
		const DWORD passed = GetTickCount() - started;
		done *next;
		EnterCriticalSection(&mine->lock);
		if ((next = mine->first))
			mine->first = next->next;
		LeaveCriticalSection(&mine->lock);
		if (next) {
			const HRESULT status = next->status;
			*sample = next->sample;
			*user = next->user;
			LocalFree(next);
			return status;
		}
		if (mine->flushing)
			return VFW_E_WRONG_STATE;
		if (timeout != INFINITE && passed >= timeout)
			return VFW_E_TIMEOUT;
		WaitForSingleObject(mine->news, timeout == INFINITE ? INFINITE : timeout - passed);
	}
}

static HRESULT WINAPI face_read_sample(IAsyncReader *self, IMediaSample *sample) { return sample ? read_into(of_face(self), sample) : E_POINTER; }

static HRESULT WINAPI face_read(IAsyncReader *self, LONGLONG at, LONG length, BYTE *to)
{
	LONG got;
	return to ? read_at(of_face(self), at, length, to, &got) : E_POINTER;
}

static HRESULT WINAPI face_length(IAsyncReader *self, LONGLONG *total, LONGLONG *available)
{
	const reader *const mine = reader_of(of_face(self));
	if (total)
		*total = mine->size;
	if (available)
		*available = mine->size;
	return S_OK;
}
