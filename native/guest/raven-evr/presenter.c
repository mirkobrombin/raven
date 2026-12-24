/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven evr component: the video presenter, which takes pictures from the mixer and draws them in a window when the clock shows their time. */
#include "../raven-mf/paced.h"
#include "evr.h"

/* The pictures that wait or are drawn, besides the one on the screen. */
enum { FRAMES = 4 };

typedef struct {
	IMFVideoPresenter presenter;
	IMFVideoDeviceID device;
	IMFTopologyServiceLookupClient client;
	IMFGetService services;
	IMFVideoDisplayControl control;
	LONG references;
	/* Held while pictures are taken from the mixer, and by what must not happen meanwhile. Taken before `lock`. */
	CRITICAL_SECTION flow;
	BOOL pumping, again, streaming;
	/* No picture follows, and whether the queue knows. */
	BOOL ending, marked;
	paced *queue;
	IMFTransform *mixer;
	IMediaEventSink *events;
	IMFSample *frames[FRAMES];
	/* Held by what follows, and while drawing. */
	CRITICAL_SECTION lock;
	IMFMediaType *type;
	SIZE size, aspect;
	IMFSample *shown;
	HWND window;
	MFVideoNormalizedRect source;
	RECT target;
	BOOL target_known, fullscreen;
	DWORD mode, preferences;
	COLORREF border;
	/* What was drawn last, 32 bits a pixel from the top. */
	BYTE *canvas;
	SIZE canvas_size;
	/* How the window was before it covered the screen. */
	LONG_PTR style;
	RECT place;
} presenter;

#define FACE(iface, member) FACE_OF(presenter, iface, member, query)

static ULONG reference(presenter *self) { return (ULONG)InterlockedIncrement(&self->references); }

static void drop_frames(presenter *self)
{
	UINT32 index;
	for (index = 0; index < FRAMES; ++index) {
		if (self->frames[index])
			IMFSample_Release(self->frames[index]);
		self->frames[index] = NULL;
	}
}

static void drop_services(presenter *self)
{
	IMFTransform *mixer;
	IMediaEventSink *events;
	EnterCriticalSection(&self->flow);
	mixer = self->mixer;
	events = self->events;
	self->mixer = NULL;
	self->events = NULL;
	LeaveCriticalSection(&self->flow);
	if (mixer)
		IMFTransform_Release(mixer);
	if (events)
		IMediaEventSink_Release(events);
}

static ULONG release(presenter *self)
{
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return (ULONG)left;
	if (self->queue) {
		end_paced(self->queue);
		free_paced(self->queue);
	}
	drop_services(self);
	drop_frames(self);
	if (self->shown)
		IMFSample_Release(self->shown);
	if (self->type)
		IMFMediaType_Release(self->type);
	LocalFree(self->canvas);
	DeleteCriticalSection(&self->flow);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
	return 0;
}
