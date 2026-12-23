/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the media source over a file, whose streams the host splits and decodes. */
#include "mfformats.h"
#include "mfsource.h"
#include <cguid.h>

enum { MOST_STREAMS = 32, LONGEST_READ = 256 * 1024 };

typedef struct request {
	struct request *next;
	IUnknown *token;
} request;

typedef struct media_source media_source;

/* A stream lives as long as its source, which counts the references to both. */
typedef struct {
	IMFMediaStream face;
	media_source *source;
	IMFMediaEventQueue *events;
	IMFStreamDescriptor *descriptor;
	RavenMediaStreamAbout about;
	RavenMediaChoice choice;
	request *first, *last;
	BOOL selected, announced, ended;
} source_stream;

struct media_source {
	IMFMediaSource face;
	IRavenSource raven;
	LONG references;
	/* Guards everything below but the byte stream, which only the thread that feeds the host uses. */
	CRITICAL_SECTION lock;
	IMFMediaEventQueue *events;
	IMFByteStream *bytes;
	HANDLE media, news, thread;
	INT64 duration;
	DWORD count;
	source_stream streams[MOST_STREAMS];
	enum { STOPPED, STARTED, PAUSED, SHUT } state;
	BOOL presented;
	volatile LONG leaving;
	BYTE *buffer;
};

static media_source *source_of_raven(IRavenSource *self) { return CONTAINING_RECORD(self, media_source, raven); }

/* ---- feeding the host ---- */

/* Hands over the part of the file the host waits for, if it waits for one. */
static BOOL feed(media_source *source)
{
	RavenMediaRange range;
	ULONG done = 0;
	if (!RavenMediaWanted(source->media, &range))
		return FALSE;
	if (range.length > LONGEST_READ)
		range.length = LONGEST_READ;
	if (range.length && (FAILED(IMFByteStream_SetCurrentPosition(source->bytes, range.offset)) ||
		FAILED(IMFByteStream_Read(source->bytes, source->buffer, range.length, &done))))
		done = 0;
	range.length = done;
	return RavenMediaFeed(source->media, &range, source->buffer);
}

static HRESULT make_sample(const RavenMediaSampleAbout *about, IMFSample **out)
{
	IMFMediaBuffer *buffer;
	HRESULT status = MFCreateMemoryBuffer(about->size ? about->size : 1, &buffer);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(status = MFCreateSample(out))) {
		IMFMediaBuffer_SetCurrentLength(buffer, about->size);
		IMFSample_AddBuffer(*out, buffer);
		if (about->time >= 0)
			IMFSample_SetSampleTime(*out, about->time);
		if (about->duration >= 0)
			IMFSample_SetSampleDuration(*out, about->duration);
		IMFSample_SetUINT32(*out, &MFSampleExtension_CleanPoint, about->key != 0);
		if (about->gap)
			IMFSample_SetUINT32(*out, &MFSampleExtension_Discontinuity, TRUE);
	}
	IMFMediaBuffer_Release(buffer);
	return status;
}

/* The next sample of a stream, or none with S_FALSE while the host has none ready and with MF_E_END_OF_STREAM after the last. */
static HRESULT take_sample(media_source *source, DWORD index, IMFSample **out)
{
	RavenMediaSampleAbout about;
	IMFMediaBuffer *buffer;
	BYTE *bytes;
	HRESULT status;
	*out = NULL;
	switch (RavenMediaTake(source->media, index, &about, NULL, 0)) {
	case RAVEN_MEDIA_WAITING:
		return S_FALSE;
	case RAVEN_MEDIA_ENDED:
		return MF_E_END_OF_STREAM;
	case RAVEN_MEDIA_FAILED:
		return MF_E_INVALID_FORMAT;
	}
	if (FAILED(status = make_sample(&about, out)))
		return status;
	if (SUCCEEDED(status = IMFSample_GetBufferByIndex(*out, 0, &buffer))) {
		if (SUCCEEDED(status = IMFMediaBuffer_Lock(buffer, &bytes, NULL, NULL))) {
			RavenMediaTake(source->media, index, &about, bytes, about.size ? about.size : 1);
			IMFMediaBuffer_Unlock(buffer);
		}
		IMFMediaBuffer_Release(buffer);
	}
	return status;
}

static void forget_requests(source_stream *stream)
{
	while (stream->first) {
		request *const item = stream->first;
		stream->first = item->next;
		if (item->token)
			IUnknown_Release(item->token);
		LocalFree(item);
	}
	stream->last = NULL;
}

/* Answers the first request of a stream; FALSE when it has to wait. */
static BOOL answer(media_source *source, DWORD index)
{
	source_stream *stream = &source->streams[index];
	request *const item = stream->first;
	IMFSample *sample;
	const HRESULT status = take_sample(source, index, &sample);
	if (status == S_FALSE)
		return FALSE;
	if (status == MF_E_END_OF_STREAM) {
		stream->ended = TRUE;
		forget_requests(stream);
		IMFMediaEventQueue_QueueEventParamVar(stream->events, MEEndOfStream, &GUID_NULL, S_OK, NULL);
		return FALSE;
	}
	if (FAILED(status)) {
		forget_requests(stream);
		IMFMediaEventQueue_QueueEventParamVar(source->events, MEError, &GUID_NULL, status, NULL);
		if (sample)
			IMFSample_Release(sample);
		return FALSE;
	}
	if (item->token)
		IMFSample_SetUnknown(sample, &MFSampleExtension_Token, item->token);
	IMFMediaEventQueue_QueueEventParamUnk(stream->events, MEMediaSample, &GUID_NULL, S_OK, (IUnknown *)sample);
	IMFSample_Release(sample);
	if (!(stream->first = item->next))
		stream->last = NULL;
	if (item->token)
		IUnknown_Release(item->token);
	LocalFree(item);
	return TRUE;
}

/* Gives what can be given and says whether a request is still open. */
static BOOL answer_all(media_source *source)
{
	BOOL open = FALSE, all_ended = TRUE;
	DWORD index;
	if (source->state != STARTED)
		return FALSE;
	for (index = 0; index < source->count; ++index) {
		source_stream *const stream = &source->streams[index];
		while (stream->first && answer(source, index))
			;
		open |= stream->first != NULL;
		all_ended &= !stream->selected || stream->ended;
	}
	if (all_ended && !source->presented) {
		source->presented = TRUE;
		IMFMediaEventQueue_QueueEventParamVar(source->events, MEEndOfPresentation, &GUID_NULL, S_OK, NULL);
	}
	return open;
}
