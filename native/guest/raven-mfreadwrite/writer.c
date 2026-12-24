/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* mfreadwrite.dll's sink writer: a media file made from the samples a program hands over. The host encodes them and puts the file
 * together, and the bytes it makes are written where they belong whenever the program comes by. */
#include "../raven-media/mfformats.h"
#include <cguid.h>
#include <mfreadwrite.h>

#define EXPORT __declspec(dllexport)

typedef struct {
	/* What the file keeps and what the program gives; the latter is the former until the program says otherwise. */
	RavenMediaTrack track;
	/* The lines of the program's pictures start with the last one. */
	BOOL upside_down;
	MF_SINK_WRITER_STATISTICS seen;
} writer_stream;

typedef struct {
	IMFSinkWriterEx face;
	LONG references;
	CRITICAL_SECTION lock;
	DWORD file;
	IMFByteStream *bytes;
	/* Opened here and closed here. */
	BOOL own;
	HANDLE media, news;
	IMFSinkWriterCallback *callback;
	DWORD count;
	writer_stream *streams;
	BOOL finished, any_sample;
	HRESULT failed;
	/* Where the byte stream stands, as far as the writer moved it. */
	UINT64 place;
} writer;

/* ---- the file ---- */

static HRESULT store(writer *self, UINT64 place, const BYTE *bytes, DWORD size)
{
	HRESULT status = S_OK;
	if (place != self->place)
		status = IMFByteStream_SetCurrentPosition(self->bytes, place);
	while (SUCCEEDED(status) && size) {
		ULONG written = 0;
		if (SUCCEEDED(status = IMFByteStream_Write(self->bytes, bytes, size, &written)) && !written)
			status = E_FAIL;
		bytes += written;
		size -= written;
		place += written;
	}
	self->place = place;
	return status;
}

/* Writes what the host has made. S_FALSE when the file is whole. */
static HRESULT write_made(writer *self)
{
	while (SUCCEEDED(self->failed)) {
		RavenMediaRange range;
		BYTE *bytes;
		const DWORD state = RavenMediaMade(self->media, &range, NULL, 0);
		if (state == RAVEN_MEDIA_WAITING)
			return S_OK;
		if (state == RAVEN_MEDIA_ENDED)
			return S_FALSE;
		if (state != RAVEN_MEDIA_READY)
			self->failed = E_FAIL;
		else if (!(bytes = LocalAlloc(LMEM_FIXED, range.length)))
			self->failed = E_OUTOFMEMORY;
		else {
			RavenMediaMade(self->media, &range, bytes, range.length);
			self->failed = store(self, range.offset, bytes, range.length);
			LocalFree(bytes);
		}
	}
	return self->failed;
}

/* ---- the object ---- */

static HRESULT WINAPI writer_query(IMFSinkWriterEx *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFSinkWriter) || guid_equal(iid, &IID_IMFSinkWriterEx) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFSinkWriterEx_AddRef(self);
	return S_OK;
}

static ULONG WINAPI writer_reference(IMFSinkWriterEx *self) { return (ULONG)InterlockedIncrement(&((writer *)self)->references); }

static void free_writer(writer *self)
{
	if (self->media)
		RavenMediaClose(self->media);
	if (self->news)
		CloseHandle(self->news);
	if (self->callback)
		IMFSinkWriterCallback_Release(self->callback);
	if (self->bytes) {
		if (self->own)
			IMFByteStream_Close(self->bytes);
		IMFByteStream_Release(self->bytes);
	}
	LocalFree(self->streams);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
}

static ULONG WINAPI writer_release(IMFSinkWriterEx *self)
{
	const LONG left = InterlockedDecrement(&((writer *)self)->references);
	if (!left)
		free_writer((writer *)self);
	return (ULONG)left;
}

/* ---- the streams ---- */

static HRESULT WINAPI writer_add(IMFSinkWriterEx *face, IMFMediaType *type, DWORD *index)
{
	writer *const self = (writer *)face;
	RavenMediaStreamAbout about;
	writer_stream *streams;
	HRESULT status = S_OK;
	if (!type || !index)
		return E_INVALIDARG;
	if (!about_type(type, &about))
		return MF_E_INVALIDMEDIATYPE;
	EnterCriticalSection(&self->lock);
	if (self->media)
		status = MF_E_INVALIDREQUEST;
	else if (!(streams = LocalAlloc(LPTR, (self->count + 1) * sizeof *streams)))
		status = E_OUTOFMEMORY;
	else {
		if (self->count)
			memcpy(streams, self->streams, self->count * sizeof *streams);
		streams[self->count].track.given = streams[self->count].track.kept = about;
		streams[self->count].seen.cb = sizeof streams->seen;
		LocalFree(self->streams);
		self->streams = streams;
		*index = self->count++;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* Pictures in RGB start with the last line, unless the type gives a stride that says otherwise. */
static BOOL starts_last(IMFMediaType *type, const RavenMediaStreamAbout *about)
{
	UINT32 stride;
	if (!about->video || about->format < RAVEN_MEDIA_BGRX || about->format > RAVEN_MEDIA_BGR16)
		return FALSE;
	return FAILED(IMFMediaType_GetUINT32(type, &MF_MT_DEFAULT_STRIDE, &stride)) || (LONG)stride < 0;
}

static HRESULT WINAPI writer_input(IMFSinkWriterEx *face, DWORD index, IMFMediaType *type, IMFAttributes *parameters)
{
	writer *const self = (writer *)face;
	RavenMediaStreamAbout about;
	HRESULT status = S_OK;
	if (!type)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (index >= self->count)
		status = MF_E_INVALIDSTREAMNUMBER;
	else if (self->media)
		status = MF_E_INVALIDREQUEST;
	else if (!about_type(type, &about) || !about.video != !self->streams[index].track.kept.video ||
		(about.format >= RAVEN_MEDIA_H264 && about.format != self->streams[index].track.kept.format) ||
		(about.video && about.format < RAVEN_MEDIA_H264 && (!about.width || !about.height)))
		status = MF_E_INVALIDMEDIATYPE;
	else {
		self->streams[index].track.given = about;
		self->streams[index].upside_down = starts_last(type, &about);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}
