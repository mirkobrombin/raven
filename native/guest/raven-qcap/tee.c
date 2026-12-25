/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the filters that give one stream to several others. One has a new pin whenever the last is connected, the other
 * one pin for what is kept and one for what is shown. Each pin has a thread, as a renderer may hold its sample while others need theirs. */
#include "qcap.h"

typedef enum { SAMPLE, SEGMENT, ENDED } what;

typedef struct entry {
	struct entry *next;
	what what;
	IMediaSample *sample;
} entry;

typedef struct {
	pin pin;
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE changed;
	entry *first, **last;
	HANDLE thread;
	BOOL busy, leaving, refused;
	/* The samples lose their times, so that they are shown at once. */
	BOOL shows;
} output;

typedef struct {
	filter filter;
	BOOL smart;
} tee;

static output *output_at(filter *self, ULONG index) { return (output *)self->pins[index + 1]; }
static ULONG outputs(const filter *self) { return self->count - 1; }

/* ---- the thread of an output ---- */

/* The sample of a preview, in a buffer of its own as the other output keeps the times. */
static HRESULT show(output *self, IMediaSample *sample)
{
	const LONG size = IMediaSample_GetActualDataLength(sample);
	BYTE *from, *to;
	IMediaSample *copy;
	HRESULT status = take_buffer(&self->pin, &copy);
	if (FAILED(status))
		return status;
	status = VFW_E_BUFFER_OVERFLOW;
	if (IMediaSample_GetSize(copy) >= size && SUCCEEDED(status = IMediaSample_GetPointer(sample, &from)) && SUCCEEDED(status = IMediaSample_GetPointer(copy, &to))) {
		memcpy(to, from, size);
		IMediaSample_SetActualDataLength(copy, size);
		IMediaSample_SetSyncPoint(copy, IMediaSample_IsSyncPoint(sample) == S_OK);
		status = deliver(&self->pin, copy);
	}
	IMediaSample_Release(copy);
	return status;
}

static void free_entry(entry *gone)
{
	if (gone->sample)
		IMediaSample_Release(gone->sample);
	LocalFree(gone);
}

static void drop_all(output *self)
{
	while (self->first) {
		entry *const gone = self->first;
		self->first = gone->next;
		free_entry(gone);
	}
	self->last = &self->first;
}
