/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The sink writer over a media sink the program brings: samples go to the sink's streams as they are given, on a presentation clock that
 * runs from the first call to write. No encoder stands between, so a stream is given what its sink takes. */
#include "../raven-media/mfformats.h"
#include <cguid.h>
#include <mfreadwrite.h>

#define EXPORT __declspec(dllexport)

typedef struct {
	IMFStreamSink *sink;
	MF_SINK_WRITER_STATISTICS seen;
} sink_stream;

typedef struct {
	IMFSinkWriterEx face;
	LONG references;
	CRITICAL_SECTION lock;
	IMFMediaSink *sink;
	IMFPresentationClock *clock;
	IMFSinkWriterCallback *callback;
	DWORD count;
	sink_stream *streams;
	BOOL writing, finished, any_sample;
} sink_writer;

static const DWORD every_stream = (DWORD)MF_SINK_WRITER_ALL_STREAMS;

static HRESULT WINAPI sink_query(IMFSinkWriterEx *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFSinkWriter) || guid_equal(iid, &IID_IMFSinkWriterEx) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFSinkWriterEx_AddRef(self);
	return S_OK;
}

static ULONG WINAPI sink_reference(IMFSinkWriterEx *self) { return (ULONG)InterlockedIncrement(&((sink_writer *)self)->references); }

static void free_sink_writer(sink_writer *self)
{
	DWORD index;
	for (index = 0; index < self->count; ++index)
		IMFStreamSink_Release(self->streams[index].sink);
	LocalFree(self->streams);
	if (self->clock)
		IMFPresentationClock_Release(self->clock);
	if (self->callback)
		IMFSinkWriterCallback_Release(self->callback);
	IMFMediaSink_Release(self->sink);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
}

static ULONG WINAPI sink_release(IMFSinkWriterEx *self)
{
	const LONG left = InterlockedDecrement(&((sink_writer *)self)->references);
	if (!left)
		free_sink_writer((sink_writer *)self);
	return (ULONG)left;
}

/* ---- the streams ---- */

/* Takes over the caller's reference to the stream. */
static HRESULT keep_stream(sink_writer *self, IMFStreamSink *stream)
{
	sink_stream *const streams = LocalAlloc(LPTR, (self->count + 1) * sizeof *streams);
	if (!streams) {
		IMFStreamSink_Release(stream);
		return E_OUTOFMEMORY;
	}
	if (self->count)
		memcpy(streams, self->streams, self->count * sizeof *streams);
	streams[self->count].sink = stream;
	streams[self->count++].seen.cb = sizeof streams->seen;
	LocalFree(self->streams);
	self->streams = streams;
	return S_OK;
}

static HRESULT take_type(IMFStreamSink *stream, IMFMediaType *type)
{
	IMFMediaTypeHandler *handler;
	HRESULT status = IMFStreamSink_GetMediaTypeHandler(stream, &handler);
	if (FAILED(status))
		return status;
	status = IMFMediaTypeHandler_IsMediaTypeSupported(handler, type, NULL);
	if (SUCCEEDED(status))
		status = IMFMediaTypeHandler_SetCurrentMediaType(handler, type);
	IMFMediaTypeHandler_Release(handler);
	return status;
}
