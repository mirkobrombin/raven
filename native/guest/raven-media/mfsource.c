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
