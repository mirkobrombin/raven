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
	/* Whether the other side asked for it since the pins are joined. */
	BOOL asked;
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

static HRESULT WINAPI face_begin_flush(IAsyncReader *self)
{
	reader_pin *const mine = of_face(self);
	InterlockedExchange(&mine->flushing, TRUE);
	SetEvent(mine->news);
	return S_OK;
}

static HRESULT WINAPI face_end_flush(IAsyncReader *self)
{
	InterlockedExchange(&of_face(self)->flushing, FALSE);
	return S_OK;
}

static IAsyncReaderVtbl face_table = {face_query, face_reference, face_release, face_allocator, face_request, face_wait, face_read_sample, face_read,
	face_length, face_begin_flush, face_end_flush};

/* ---- the pin ---- */

static BOOL pin_accepts(pin *self, const AM_MEDIA_TYPE *type)
{
	const AM_MEDIA_TYPE *const mine = &((reader *)self->owner)->type;
	return same(&type->majortype, &MEDIATYPE_Stream) &&
		(same(&type->subtype, &mine->subtype) || same(&type->subtype, &MEDIASUBTYPE_None) || same(&type->subtype, &GUID_NULL));
}

static HRESULT pin_offer(pin *self, ULONG index, AM_MEDIA_TYPE *out)
{
	const AM_MEDIA_TYPE *const mine = &((reader *)self->owner)->type;
	const BOOL known = !same(&mine->subtype, &MEDIASUBTYPE_None);
	HRESULT status;
	if (index > (ULONG)known)
		return VFW_S_NO_MORE_ITEMS;
	if (SUCCEEDED(status = copy_type(out, mine)) && index)
		out->subtype = MEDIASUBTYPE_None;
	return status;
}

static HRESULT pin_query(pin *self, REFIID iid, void **out)
{
	if (!same(iid, &IID_IAsyncReader))
		return E_NOINTERFACE;
	((reader_pin *)self)->asked = TRUE;
	*out = &((reader_pin *)self)->face;
	reference_filter(self->owner);
	return S_OK;
}

/* Nothing is sent from here: a pin that did not ask for the calls it reads with cannot be served. */
static HRESULT pin_joined(pin *self) { return ((reader_pin *)self)->asked = FALSE, S_OK; }
static HRESULT pin_reached(pin *self) { return ((reader_pin *)self)->asked ? S_OK : VFW_E_NO_TRANSPORT; }

static const pin_class reader_pin_class = {.accepts = pin_accepts, .offer = pin_offer, .query = pin_query, .joined = pin_joined, .reached = pin_reached, .pulled = TRUE};

/* ---- the file ---- */

static BOOL starts(const BYTE *bytes, DWORD count, DWORD at, const char *mark)
{
	const DWORD length = lstrlenA(mark);
	return at + length <= count && !memcmp(bytes + at, mark, length);
}

/* What the first bytes of the file say about the rest. */
static GUID recognize(HANDLE file)
{
	BYTE bytes[16];
	DWORD count = 0;
	if (!ReadFile(file, bytes, sizeof bytes, &count, NULL))
		count = 0;
	if (starts(bytes, count, 0, "RIFF") && starts(bytes, count, 8, "AVI "))
		return MEDIASUBTYPE_Avi;
	if (starts(bytes, count, 0, "RIFF") && starts(bytes, count, 8, "WAVE"))
		return MEDIASUBTYPE_WAVE;
	if (count >= 4 && !bytes[0] && !bytes[1] && bytes[2] == 1 && bytes[3] == 0xba)
		return bytes[4] >> 6 == 1 ? MEDIASUBTYPE_MPEG2_PROGRAM : MEDIASUBTYPE_MPEG1System;
	if (count >= 4 && !bytes[0] && !bytes[1] && bytes[2] == 1 && bytes[3] == 0xb3)
		return MEDIASUBTYPE_MPEG1Video;
	if (starts(bytes, count, 0, "ID3") || (count >= 2 && bytes[0] == 0xff && bytes[1] >= 0xe0))
		return MEDIASUBTYPE_MPEG1Audio;
	if (starts(bytes, count, 0, "FORM"))
		return MEDIASUBTYPE_AIFF;
	if (starts(bytes, count, 0, ".snd"))
		return MEDIASUBTYPE_AU;
	if (starts(bytes, count, 4, "moov") || starts(bytes, count, 4, "mdat"))
		return MEDIASUBTYPE_QTMovie;
	return MEDIASUBTYPE_None;
}

static HRESULT query_reader(reader *self, REFIID iid, void **out) { return query_filter(&self->filter, iid, out); }
static ULONG reference_reader(reader *self) { return reference_filter(&self->filter); }
static ULONG release_reader(reader *self) { return release_filter(&self->filter); }

FACE_OF(reader, IFileSourceFilter, source, query_reader, reference_reader, release_reader)

static HRESULT WINAPI source_load(IFileSourceFilter *self, LPCOLESTR path, const AM_MEDIA_TYPE *type)
{
	reader *const mine = of_source(self);
	reader_pin *made;
	LARGE_INTEGER size;
	if (!path)
		return E_POINTER;
	if (mine->path)
		return E_FAIL;
	mine->file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	if (mine->file == INVALID_HANDLE_VALUE || !GetFileSizeEx(mine->file, &size))
		return HRESULT_FROM_WIN32(GetLastError());
	mine->size = size.QuadPart;
	if (!(mine->path = LocalAlloc(LMEM_FIXED, (lstrlenW(path) + 1) * sizeof *path)))
		return E_OUTOFMEMORY;
	lstrcpyW(mine->path, path);
	if (type && !same(&type->majortype, &GUID_NULL))
		copy_type(&mine->type, type);
	else {
		mine->type.majortype = MEDIATYPE_Stream;
		mine->type.subtype = recognize(mine->file);
	}
	mine->type.bFixedSizeSamples = TRUE;
	mine->type.lSampleSize = 1;
	if (!(made = (reader_pin *)add_pin(&mine->filter, sizeof *made, PINDIR_OUTPUT, L"Output", &reader_pin_class)))
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &face_table;
	InitializeCriticalSection(&made->lock);
	made->news = CreateEventW(NULL, FALSE, FALSE, NULL);
	return S_OK;
}

static HRESULT WINAPI source_file(IFileSourceFilter *self, LPOLESTR *out, AM_MEDIA_TYPE *type)
{
	const reader *const mine = of_source(self);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (type)
		memset(type, 0, sizeof *type);
	if (!mine->path)
		return S_OK;
	if (type)
		copy_type(type, &mine->type);
	if (!(*out = CoTaskMemAlloc((lstrlenW(mine->path) + 1) * sizeof **out)))
		return E_OUTOFMEMORY;
	lstrcpyW(*out, mine->path);
	return S_OK;
}

static IFileSourceFilterVtbl source_table = {source_query, source_reference, source_release, source_load, source_file};

static HRESULT reader_query(filter *self, REFIID iid, void **out)
{
	if (!same(iid, &IID_IFileSourceFilter))
		return E_NOINTERFACE;
	*out = &((reader *)self)->source;
	reference_filter(self);
	return S_OK;
}

static void reader_destroy(filter *self)
{
	reader *const mine = (reader *)self;
	if (self->count) {
		reader_pin *const only = (reader_pin *)self->pins[0];
		while (only->first) {
			done *const old = only->first;
			only->first = old->next;
			IMediaSample_Release(old->sample);
			LocalFree(old);
		}
		CloseHandle(only->news);
		DeleteCriticalSection(&only->lock);
	}
	if (mine->file && mine->file != INVALID_HANDLE_VALUE)
		CloseHandle(mine->file);
	LocalFree(mine->path);
	clear_type(&mine->type);
}

static const filter_class reader_class = {.query = reader_query, .destroy = reader_destroy};

HRESULT make_reader(IUnknown *outer, REFIID iid, void **out)
{
	reader *const made = (reader *)make_filter(sizeof *made, &CLSID_AsyncReader, outer, &reader_class);
	if (made)
		made->source.lpVtbl = &source_table;
	return hand_over(&made->filter, iid, out);
}
