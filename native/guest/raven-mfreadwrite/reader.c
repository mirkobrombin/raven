/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* mfreadwrite.dll's source reader: the samples of a media source, one after the other, in the types the program asks for. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include "../raven-media/mfsource.h"

#define EXPORT __declspec(dllexport)

typedef struct reader reader;

/* A sample, or a flag with none, on its way to the program. */
typedef struct delivery {
	struct delivery *next;
	IMFSample *sample;
	LONGLONG time;
	DWORD flags;
	HRESULT status;
} delivery;

/* The listener for the events of a stream, or of the source itself. */
typedef struct {
	IMFAsyncCallback face;
	reader *reader;
	DWORD index;
} listener;

typedef struct {
	listener listener;
	IMFMediaStream *stream;
	IMFStreamDescriptor *descriptor;
	IMFMediaType *type;
	delivery *first, *last;
	/* The samples the program waits for, and those the source was asked for. */
	DWORD wanted, requested;
	/* How often the source was started and has not said so on this stream yet: what it still delivers is from before. */
	DWORD starting;
	/* What comes again from before this time after a start in the middle was delivered already. */
	LONGLONG reached;
	BOOL video, selected, ended, changed, flushed;
} reader_stream;

struct reader {
	IMFSourceReader face;
	LONG references;
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE arrived;
	IMFMediaSource *source;
	IRavenSource *raven;
	IMFPresentationDescriptor *presentation;
	IMFSourceReaderCallback *callback;
	listener listener;
	HRESULT failed;
	DWORD count, next;
	/* The source runs with the streams and types as they are now; it is started again when they change. */
	BOOL runs, begun, closes_source, closed;
	/* The program's functions are called by one thread at a time, in order. */
	BOOL calling, all_flushed;
	/* Where the program last went. */
	LONGLONG position;
	reader_stream streams[];
};

static BOOL same(REFGUID left, REFGUID right) { return !memcmp(left, right, sizeof(GUID)); }

/* ---- deliveries ---- */

static void deliver(reader_stream *stream, IMFSample *sample, LONGLONG time, DWORD flags, HRESULT status)
{
	delivery *const item = LocalAlloc(LPTR, sizeof *item);
	if (!item)
		return;
	if ((item->sample = sample))
		IMFSample_AddRef(sample);
	item->time = time;
	item->flags = flags;
	item->status = status;
	if (stream->last)
		stream->last->next = item;
	else
		stream->first = item;
	stream->last = item;
}
