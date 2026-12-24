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
