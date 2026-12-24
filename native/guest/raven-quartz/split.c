/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter that splits a media file into its streams and decodes them, both on the host. It pulls the file from
 * the filter before it, hands the host the parts that it asks for, and has a thread for each stream that somebody shows. */
#include "quartz.h"
#include "../../nt/raven_media.h"

enum { LONGEST_READ = 0x40000, MOST_STREAMS = 32 };

typedef struct splitter splitter;

typedef struct {
	pin pin;
	IMediaSeeking seeking;
	DWORD index;
	RavenMediaStreamAbout about;
	HANDLE thread;
	/* The bytes of the sample on its way, when they cannot go straight into a buffer of the next filter. */
	BYTE *bytes;
	SIZE_T room;
} output;

struct splitter {
	filter filter;
	IAsyncReader *file;
	LONGLONG size, duration;
	HANDLE media, news, pump;
	BYTE *buffer;
	/* The threads of the streams wait here until the host says something new. */
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE changed;
	ULONG turn;
	BOOL leaving;
	/* Where the streams start and end, and how fast they run. */
	CRITICAL_SECTION seeks;
	LONGLONG from, until;
	double rate;
	BOOL starts;
};

static splitter *splitter_of(const pin *self) { return (splitter *)self->owner; }

/* ---- the file ---- */

/* Hands over the part of the file the host waits for, if it waits for one. */
static BOOL feed(splitter *self)
{
	RavenMediaRange range;
	if (!RavenMediaWanted(self->media, &range))
		return FALSE;
	if (range.length > LONGEST_READ)
		range.length = LONGEST_READ;
	if ((LONGLONG)range.offset >= self->size)
		range.length = 0;
	else if ((LONGLONG)range.length > self->size - (LONGLONG)range.offset)
		range.length = (UINT32)(self->size - range.offset);
	if (range.length && FAILED(IAsyncReader_SyncRead(self->file, range.offset, range.length, self->buffer)))
		range.length = 0;
	return RavenMediaFeed(self->media, &range, self->buffer);
}

static DWORD WINAPI pump(void *argument)
{
	splitter *const self = argument;
	while (!self->leaving) {
		const BOOL fed = feed(self);
		EnterCriticalSection(&self->lock);
		++self->turn;
		LeaveCriticalSection(&self->lock);
		WakeAllConditionVariable(&self->changed);
		if (!fed)
			WaitForSingleObject(self->news, INFINITE);
	}
	return 0;
}

/* ---- the types of a stream ---- */

static const struct {
	DWORD format;
	const GUID *subtype;
	WORD bits;
	DWORD code;
} pictures[] = {
	{RAVEN_MEDIA_NV12, &MEDIASUBTYPE_NV12, 12, MAKEFOURCC('N', 'V', '1', '2')}, {RAVEN_MEDIA_YV12, &MEDIASUBTYPE_YV12, 12, MAKEFOURCC('Y', 'V', '1', '2')},
	{RAVEN_MEDIA_YUY2, &MEDIASUBTYPE_YUY2, 16, MAKEFOURCC('Y', 'U', 'Y', '2')}, {RAVEN_MEDIA_UYVY, &MEDIASUBTYPE_UYVY, 16, MAKEFOURCC('U', 'Y', 'V', 'Y')},
	{RAVEN_MEDIA_I420, &MEDIASUBTYPE_IYUV, 12, MAKEFOURCC('I', 'Y', 'U', 'V')}, {RAVEN_MEDIA_BGRX, &MEDIASUBTYPE_RGB32, 32, BI_RGB},
	{RAVEN_MEDIA_BGR, &MEDIASUBTYPE_RGB24, 24, BI_RGB}, {RAVEN_MEDIA_BGR16, &MEDIASUBTYPE_RGB565, 16, BI_BITFIELDS}
};
