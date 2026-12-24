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

static HRESULT query(presenter *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFVideoPresenter) || same(iid, &IID_IMFClockStateSink) ? (void *)&self->presenter :
		same(iid, &IID_IMFVideoDeviceID) ? (void *)&self->device :
		same(iid, &IID_IMFTopologyServiceLookupClient) ? (void *)&self->client :
		same(iid, &IID_IMFGetService) ? (void *)&self->services :
		same(iid, &IID_IMFVideoDisplayControl) ? (void *)&self->control : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference(self);
	return S_OK;
}

static HRESULT leave(presenter *self, HRESULT status)
{
	LeaveCriticalSection(&self->lock);
	return status;
}

static void notify(presenter *self, LONG code, LONG_PTR value)
{
	IMediaEventSink *events;
	EnterCriticalSection(&self->flow);
	if ((events = self->events))
		IMediaEventSink_AddRef(events);
	LeaveCriticalSection(&self->flow);
	if (events) {
		IMediaEventSink_Notify(events, code, value, 0);
		IMediaEventSink_Release(events);
	}
}

/* ---- drawing, with the lock held ---- */

/* Where the picture lies in a target of that size. */
static RECT fit(const presenter *self, LONG width, LONG height)
{
	const double across = (self->source.right - self->source.left) * self->aspect.cx, down = (self->source.bottom - self->source.top) * self->aspect.cy;
	RECT out = {0, 0, width, height};
	if (!(self->mode & MFVideoARMode_PreservePicture) || across <= 0 || down <= 0)
		return out;
	if (width * down > height * across) {
		const LONG used = max((LONG)(height * across / down + 0.5), 1);
		out.left = (width - used) / 2;
		out.right = out.left + used;
	} else {
		const LONG used = max((LONG)(width * down / across + 0.5), 1);
		out.top = (height - used) / 2;
		out.bottom = out.top + used;
	}
	return out;
}

static BOOL size_canvas(presenter *self, LONG width, LONG height)
{
	if (self->canvas && self->canvas_size.cx == width && self->canvas_size.cy == height)
		return TRUE;
	LocalFree(self->canvas);
	self->canvas_size = (SIZE){width, height};
	return (self->canvas = LocalAlloc(LMEM_FIXED, (SIZE_T)width * height * 4)) != NULL;
}

/* Draws the part of the picture to show over that part of the canvas. */
static HRESULT draw_canvas(presenter *self, const RECT *part)
{
	picture from = {.format = D3DFMT_X8R8G8B8};
	const UINT32 left = (UINT32)(self->source.left * self->size.cx), top = (UINT32)(self->source.top * self->size.cy);
	const LONG pitch = self->canvas_size.cx * 4;
	IMFMediaBuffer *buffer;
	IMF2DBuffer *flat;
	BYTE *first;
	HRESULT status;
	from.width = max((UINT32)(self->source.right * self->size.cx + 0.5f), left + 1) - left;
	from.height = max((UINT32)(self->source.bottom * self->size.cy + 0.5f), top + 1) - top;
	if (left + from.width > (UINT32)self->size.cx || top + from.height > (UINT32)self->size.cy)
		return E_INVALIDARG;
	if (FAILED(status = IMFSample_GetBufferByIndex(self->shown, 0, &buffer)))
		return status;
	if (SUCCEEDED(status = IMFMediaBuffer_QueryInterface(buffer, &IID_IMF2DBuffer, (void **)&flat))) {
		if (SUCCEEDED(status = IMF2DBuffer_Lock2D(flat, &first, &from.stride))) {
			from.bytes = first + (LONG_PTR)top * from.stride + (SIZE_T)left * 4;
			status = draw_picture(&from, self->canvas + (SIZE_T)part->top * pitch + (SIZE_T)part->left * 4, pitch, (UINT32)(part->right - part->left),
				(UINT32)(part->bottom - part->top));
			IMF2DBuffer_Unlock2D(flat);
		}
		IMF2DBuffer_Release(flat);
	}
	IMFMediaBuffer_Release(buffer);
	return status;
}
