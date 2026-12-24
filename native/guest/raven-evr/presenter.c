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

static void fill_border(presenter *self)
{
	const DWORD colour = (DWORD)GetRValue(self->border) << 16 | (DWORD)GetGValue(self->border) << 8 | GetBValue(self->border);
	const SIZE_T count = (SIZE_T)self->canvas_size.cx * self->canvas_size.cy;
	SIZE_T index;
	for (index = 0; index < count; ++index)
		((DWORD *)self->canvas)[index] = colour;
}

static RECT target_of(const presenter *self)
{
	RECT out = self->target;
	if (!self->target_known || self->fullscreen)
		GetClientRect(self->window, &out);
	return out;
}

static HRESULT paint(presenter *self)
{
	BITMAPINFO info = {.bmiHeader = {.biSize = sizeof info.bmiHeader, .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB}};
	RECT target, part;
	LONG width, height;
	HRESULT status = S_OK;
	HDC dc;
	if (!self->window || !IsWindow(self->window))
		return S_OK;
	target = target_of(self);
	width = target.right - target.left;
	height = target.bottom - target.top;
	if (width <= 0 || height <= 0 || width > 32767 || height > 32767)
		return S_OK;
	if (!size_canvas(self, width, height))
		return E_OUTOFMEMORY;
	part = self->shown ? fit(self, width, height) : (RECT){0, 0, 0, 0};
	if (part.left || part.top || part.right != width || part.bottom != height)
		fill_border(self);
	if (self->shown && FAILED(status = draw_canvas(self, &part)))
		return status;
	if (!(dc = GetDC(self->window)))
		return HRESULT_FROM_WIN32(GetLastError());
	info.bmiHeader.biWidth = width;
	info.bmiHeader.biHeight = -height;
	if (self->shown && self->preferences & MFVideoRenderPrefs_DoNotRenderBorder)
		IntersectClipRect(dc, target.left + part.left, target.top + part.top, target.left + part.right, target.top + part.bottom);
	SetDIBitsToDevice(dc, target.left, target.top, (DWORD)width, (DWORD)height, 0, 0, 0, (UINT)height, self->canvas, &info, DIB_RGB_COLORS);
	ReleaseDC(self->window, dc);
	return status;
}

static void show(void *owner, IMFSample *sample)
{
	presenter *const self = owner;
	EnterCriticalSection(&self->lock);
	IMFSample_AddRef(sample);
	if (self->shown)
		IMFSample_Release(self->shown);
	self->shown = sample;
	paint(self);
	LeaveCriticalSection(&self->lock);
}

/* ---- pictures from the mixer, with the flow held ---- */

static HRESULT make_frames(presenter *self, SIZE size)
{
	IMFMediaBuffer *buffer;
	HRESULT status = S_OK;
	UINT32 index;
	drop_frames(self);
	for (index = 0; index < FRAMES && SUCCEEDED(status); ++index)
		if (SUCCEEDED(status = MFCreateSample(&self->frames[index])) &&
			SUCCEEDED(status = MFCreate2DMediaBuffer((DWORD)size.cx, (DWORD)size.cy, D3DFMT_X8R8G8B8, FALSE, &buffer))) {
			status = IMFSample_AddBuffer(self->frames[index], buffer);
			IMFMediaBuffer_Release(buffer);
		}
	if (FAILED(status))
		drop_frames(self);
	return status;
}

/* The picture's size on a screen with square pixels, in the smallest numbers. */
static SIZE aspect_of(IMFMediaType *type, SIZE size)
{
	UINT64 ratio, across = (UINT64)size.cx, down = (UINT64)size.cy, left, right;
	if (SUCCEEDED(IMFMediaType_GetUINT64(type, &MF_MT_PIXEL_ASPECT_RATIO, &ratio)) && ratio >> 32 && (UINT32)ratio) {
		across *= ratio >> 32;
		down *= (UINT32)ratio;
	}
	for (left = across, right = down; right;) {
		const UINT64 rest = left % right;
		left = right;
		right = rest;
	}
	across /= left;
	down /= left;
	while (across > MAXLONG || down > MAXLONG) {
		across = max(across / 2, 1);
		down = max(down / 2, 1);
	}
	return (SIZE){(LONG)across, (LONG)down};
}

static HRESULT take_type(presenter *self, IMFMediaType *type)
{
	GUID subtype;
	UINT64 packed;
	SIZE size, aspect;
	HRESULT status;
	if (FAILED(status = IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &subtype)) || FAILED(status = IMFMediaType_GetUINT64(type, &MF_MT_FRAME_SIZE, &packed)))
		return status;
	size = (SIZE){(LONG)(packed >> 32), (LONG)(UINT32)packed};
	if ((!same(&subtype, &MFVideoFormat_RGB32) && !same(&subtype, &MFVideoFormat_ARGB32)) || size.cx <= 0 || size.cy <= 0)
		return MF_E_INVALIDMEDIATYPE;
	aspect = aspect_of(type, size);
	if (FAILED(status = make_frames(self, size)) || FAILED(status = IMFTransform_SetOutputType(self->mixer, 0, type, 0)))
		return status;
	EnterCriticalSection(&self->lock);
	if (self->shown)
		IMFSample_Release(self->shown);
	self->shown = NULL;
	if (self->type)
		IMFMediaType_Release(self->type);
	self->type = type;
	IMFMediaType_AddRef(type);
	self->size = size;
	self->aspect = aspect;
	return leave(self, S_OK);
}

static HRESULT negotiate(presenter *self)
{
	HRESULT status = MF_E_INVALIDREQUEST;
	DWORD index;
	if (!self->mixer)
		return status;
	flush_paced(self->queue);
	for (index = 0;; ++index) {
		IMFMediaType *type;
		const HRESULT found = IMFTransform_GetOutputAvailableType(self->mixer, 0, index, &type);
		if (FAILED(found))
			return index && found == MF_E_NO_MORE_TYPES ? status : found;
		status = take_type(self, type);
		IMFMediaType_Release(type);
		if (SUCCEEDED(status))
			return status;
	}
}

/* A picture that only this holds; the samples come from mfplat.dll, which counts exactly. */
static IMFSample *free_frame(presenter *self)
{
	UINT32 index;
	for (index = 0; index < FRAMES; ++index) {
		IMFSample *const frame = self->frames[index];
		if (!frame)
			continue;
		IMFSample_AddRef(frame);
		if (IMFSample_Release(frame) == 1)
			return frame;
	}
	return NULL;
}

/* Takes one picture. FALSE when there is none, or no room for it. */
static BOOL pull(presenter *self)
{
	MFT_OUTPUT_DATA_BUFFER data = {0};
	DWORD flags;
	HRESULT status;
	if (!self->mixer || !self->streaming || !(data.pSample = free_frame(self)))
		return FALSE;
	status = IMFTransform_ProcessOutput(self->mixer, 0, 1, &data, &flags);
	if (data.pEvents)
		IMFCollection_Release(data.pEvents);
	if (status == MF_E_TRANSFORM_STREAM_CHANGE || status == MF_E_TRANSFORM_TYPE_NOT_SET)
		return SUCCEEDED(negotiate(self));
	if (SUCCEEDED(status))
		return SUCCEEDED(add_paced(self->queue, data.pSample));
	if (status == MF_E_TRANSFORM_NEED_MORE_INPUT && self->ending && !self->marked) {
		self->marked = TRUE;
		mark_paced(self->queue, TRUE, NULL);
	} else if (status != MF_E_TRANSFORM_NEED_MORE_INPUT)
		notify(self, EC_ERRORABORT, status);
	return FALSE;
}

static void pump(presenter *self)
{
	EnterCriticalSection(&self->flow);
	self->again = TRUE;
	/* The mixer may ask for more while it gives a picture, and what comes then is taken by the call already running. */
	if (!self->pumping) {
		self->pumping = TRUE;
		while (self->again) {
			self->again = FALSE;
			while (pull(self))
				;
		}
		self->pumping = FALSE;
	}
	LeaveCriticalSection(&self->flow);
}

static void left(void *owner) { pump(owner); }
static void reached(void *owner) { notify(owner, EC_COMPLETE, S_OK); }

/* ---- IMFVideoPresenter ---- */

FACE(IMFVideoPresenter, presenter)

static HRESULT WINAPI presenter_start(IMFVideoPresenter *face, MFTIME moment, LONGLONG offset)
{
	presenter *const self = of_presenter(face);
	const HRESULT status = start_paced(self->queue, offset);
	pump(self);
	return status;
}

static HRESULT WINAPI presenter_stop(IMFVideoPresenter *face, MFTIME moment)
{
	presenter *const self = of_presenter(face);
	HRESULT status;
	EnterCriticalSection(&self->flow);
	self->ending = self->marked = FALSE;
	status = stop_paced(self->queue);
	LeaveCriticalSection(&self->flow);
	return status;
}

static HRESULT WINAPI presenter_pause(IMFVideoPresenter *self, MFTIME moment) { return pause_paced(of_presenter(self)->queue); }
static HRESULT WINAPI presenter_restart(IMFVideoPresenter *self, MFTIME moment) { return restart_paced(of_presenter(self)->queue); }
static HRESULT WINAPI presenter_rate(IMFVideoPresenter *self, MFTIME moment, float rate) { return S_OK; }

static HRESULT WINAPI presenter_message(IMFVideoPresenter *face, MFVP_MESSAGE_TYPE message, ULONG_PTR value)
{
	presenter *const self = of_presenter(face);
	HRESULT status = S_OK;
	if (message == MFVP_MESSAGE_STEP || message == MFVP_MESSAGE_CANCELSTEP)
		return E_NOTIMPL;
	EnterCriticalSection(&self->flow);
	if (message == MFVP_MESSAGE_INVALIDATEMEDIATYPE)
		status = negotiate(self);
	else if (message == MFVP_MESSAGE_FLUSH) {
		self->ending = self->marked = FALSE;
		status = flush_paced(self->queue);
	} else if (message == MFVP_MESSAGE_BEGINSTREAMING)
		self->streaming = TRUE;
	else if (message == MFVP_MESSAGE_ENDSTREAMING)
		self->streaming = FALSE;
	else if (message == MFVP_MESSAGE_ENDOFSTREAM)
		self->ending = TRUE;
	else if (message == MFVP_MESSAGE_PROCESSINPUTNOTIFY)
		self->ending = self->marked = FALSE;
	LeaveCriticalSection(&self->flow);
	pump(self);
	return status;
}

static HRESULT WINAPI presenter_type(IMFVideoPresenter *face, IMFVideoMediaType **out)
{
	presenter *const self = of_presenter(face);
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&self->lock);
	return leave(self, self->type ? IMFMediaType_QueryInterface(self->type, &IID_IMFVideoMediaType, (void **)out) : MF_E_NOT_INITIALIZED);
}

static IMFVideoPresenterVtbl presenter_table = {
	presenter_query, presenter_reference, presenter_release, presenter_start, presenter_stop, presenter_pause, presenter_restart, presenter_rate,
	presenter_message, presenter_type
};

/* ---- its place in the renderer ---- */

FACE(IMFVideoDeviceID, device)
static HRESULT WINAPI device_id(IMFVideoDeviceID *self, IID *out) { return device_kind(out); }
static IMFVideoDeviceIDVtbl device_table = {device_query, device_reference, device_release, device_id};

FACE(IMFTopologyServiceLookupClient, client)

static HRESULT WINAPI client_init(IMFTopologyServiceLookupClient *face, IMFTopologyServiceLookup *lookup)
{
	presenter *const self = of_client(face);
	IMFTransform *mixer = NULL;
	IMediaEventSink *events = NULL;
	IMFClock *clock = NULL;
	IMFPresentationClock *presentation = NULL;
	DWORD count = 1;
	HRESULT status;
	if (!lookup)
		return E_POINTER;
	if (FAILED(status = IMFTopologyServiceLookup_LookupService(lookup, MF_SERVICE_LOOKUP_GLOBAL, 0, &MR_VIDEO_MIXER_SERVICE, &IID_IMFTransform, (void **)&mixer, &count)))
		return status;
	count = 1;
	if (FAILED(status = IMFTopologyServiceLookup_LookupService(lookup, MF_SERVICE_LOOKUP_GLOBAL, 0, &MR_VIDEO_RENDER_SERVICE, &IID_IMediaEventSink, (void **)&events, &count))) {
		IMFTransform_Release(mixer);
		return status;
	}
	/* Without a clock pictures are shown as they come. */
	count = 1;
	if (SUCCEEDED(IMFTopologyServiceLookup_LookupService(lookup, MF_SERVICE_LOOKUP_GLOBAL, 0, &MR_VIDEO_RENDER_SERVICE, &IID_IMFClock, (void **)&clock, &count))) {
		IMFClock_QueryInterface(clock, &IID_IMFPresentationClock, (void **)&presentation);
		IMFClock_Release(clock);
	}
	set_paced_clock(self->queue, presentation);
	if (presentation)
		IMFPresentationClock_Release(presentation);
	drop_services(self);
	EnterCriticalSection(&self->flow);
	self->mixer = mixer;
	self->events = events;
	LeaveCriticalSection(&self->flow);
	return S_OK;
}

static HRESULT WINAPI client_drop(IMFTopologyServiceLookupClient *self)
{
	set_paced_clock(of_client(self)->queue, NULL);
	drop_services(of_client(self));
	return S_OK;
}

static IMFTopologyServiceLookupClientVtbl client_table = {client_query, client_reference, client_release, client_init, client_drop};

FACE(IMFGetService, services)

static HRESULT WINAPI services_get(IMFGetService *self, REFGUID service, REFIID iid, void **out)
{
	return same(service, &MR_VIDEO_RENDER_SERVICE) ? query(of_services(self), iid, out) : MF_E_UNSUPPORTED_SERVICE;
}

static IMFGetServiceVtbl services_table = {services_query, services_reference, services_release, services_get};

/* ---- IMFVideoDisplayControl ---- */

FACE(IMFVideoDisplayControl, control)

static HRESULT WINAPI control_size(IMFVideoDisplayControl *face, SIZE *size, SIZE *aspect)
{
	presenter *const self = of_control(face);
	if (!size && !aspect)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if (size)
		*size = self->size;
	if (aspect)
		*aspect = self->aspect;
	return leave(self, S_OK);
}

static HRESULT WINAPI control_ideal_size(IMFVideoDisplayControl *self, SIZE *least, SIZE *most)
{
	if (!least && !most)
		return E_POINTER;
	if (least)
		*least = (SIZE){1, 1};
	if (most)
		*most = (SIZE){GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
	return S_OK;
}

static HRESULT WINAPI control_set_position(IMFVideoDisplayControl *face, const MFVideoNormalizedRect *source, const LPRECT target)
{
	presenter *const self = of_control(face);
	if (!source && !target)
		return E_POINTER;
	if (source && !(source->left >= 0 && source->top >= 0 && source->right <= 1 && source->bottom <= 1 && source->left <= source->right && source->top <= source->bottom))
		return E_INVALIDARG;
	if (target && (target->left > target->right || target->top > target->bottom))
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (source)
		self->source = *source;
	if (target) {
		self->target = *target;
		self->target_known = TRUE;
	}
	return leave(self, self->shown ? paint(self) : S_OK);
}

static HRESULT WINAPI control_position(IMFVideoDisplayControl *face, MFVideoNormalizedRect *source, LPRECT target)
{
	presenter *const self = of_control(face);
	if (!source || !target)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	*source = self->source;
	*target = self->target;
	if (!self->target_known && self->window)
		GetClientRect(self->window, target);
	return leave(self, S_OK);
}

static HRESULT WINAPI control_set_mode(IMFVideoDisplayControl *face, DWORD mode)
{
	presenter *const self = of_control(face);
	if (mode & ~(DWORD)MFVideoARMode_Mask)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	self->mode = mode;
	return leave(self, S_OK);
}

static HRESULT WINAPI control_mode(IMFVideoDisplayControl *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = of_control(self)->mode;
	return S_OK;
}

static HRESULT WINAPI control_set_window(IMFVideoDisplayControl *face, HWND window)
{
	presenter *const self = of_control(face);
	if (!IsWindow(window))
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	self->window = window;
	return leave(self, self->shown ? paint(self) : S_OK);
}

static HRESULT WINAPI control_window(IMFVideoDisplayControl *self, HWND *out)
{
	if (!out)
		return E_POINTER;
	*out = of_control(self)->window;
	return S_OK;
}

static HRESULT WINAPI control_repaint(IMFVideoDisplayControl *face)
{
	presenter *const self = of_control(face);
	EnterCriticalSection(&self->lock);
	return leave(self, paint(self));
}

static HRESULT WINAPI control_image(IMFVideoDisplayControl *face, BITMAPINFOHEADER *header, BYTE **bytes, DWORD *size, LONGLONG *time)
{
	presenter *const self = of_control(face);
	IMFMediaBuffer *buffer;
	IMF2DBuffer *flat;
	BYTE *first, *copy;
	LONG pitch, line;
	HRESULT status;
	if (!header || !bytes || !size)
		return E_POINTER;
	if (header->biSize != sizeof *header)
		return E_INVALIDARG;
	*bytes = NULL;
	*size = 0;
	EnterCriticalSection(&self->lock);
	if (!self->shown)
		return leave(self, MF_E_INVALIDREQUEST);
	if (FAILED(status = IMFSample_GetBufferByIndex(self->shown, 0, &buffer)))
		return leave(self, status);
	if (SUCCEEDED(status = IMFMediaBuffer_QueryInterface(buffer, &IID_IMF2DBuffer, (void **)&flat))) {
		const SIZE_T row = (SIZE_T)self->size.cx * 4;
		if (!(copy = CoTaskMemAlloc(row * self->size.cy)))
			status = E_OUTOFMEMORY;
		else if (SUCCEEDED(status = IMF2DBuffer_Lock2D(flat, &first, &pitch))) {
			for (line = 0; line < self->size.cy; ++line)
				memcpy(copy + (self->size.cy - 1 - line) * row, first + (LONG_PTR)line * pitch, row);
			IMF2DBuffer_Unlock2D(flat);
			memset(header, 0, sizeof *header);
			header->biSize = sizeof *header;
			header->biWidth = self->size.cx;
			header->biHeight = self->size.cy;
			header->biPlanes = 1;
			header->biBitCount = 32;
			header->biSizeImage = *size = (DWORD)(row * self->size.cy);
			*bytes = copy;
			if (time && FAILED(IMFSample_GetSampleTime(self->shown, time)))
				*time = 0;
		} else
			CoTaskMemFree(copy);
		IMF2DBuffer_Release(flat);
	}
	IMFMediaBuffer_Release(buffer);
	return leave(self, status);
}

static HRESULT WINAPI control_set_border(IMFVideoDisplayControl *face, COLORREF colour)
{
	presenter *const self = of_control(face);
	EnterCriticalSection(&self->lock);
	self->border = colour;
	return leave(self, S_OK);
}

static HRESULT WINAPI control_border(IMFVideoDisplayControl *self, COLORREF *out)
{
	if (!out)
		return E_POINTER;
	*out = of_control(self)->border;
	return S_OK;
}

static HRESULT WINAPI control_set_preferences(IMFVideoDisplayControl *face, DWORD flags)
{
	presenter *const self = of_control(face);
	if (flags & ~(DWORD)MFVideoRenderPrefs_Mask)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	self->preferences = flags;
	return leave(self, S_OK);
}

static HRESULT WINAPI control_preferences(IMFVideoDisplayControl *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = of_control(self)->preferences;
	return S_OK;
}

/* The window covers its monitor without a frame, and later goes back to its place. */
static HRESULT WINAPI control_set_fullscreen(IMFVideoDisplayControl *face, WINBOOL whole)
{
	presenter *const self = of_control(face);
	MONITORINFO monitor = {.cbSize = sizeof monitor};
	LONG_PTR style;
	RECT place;
	HWND window;
	EnterCriticalSection(&self->lock);
	window = self->window;
	if (!window || !whole == !self->fullscreen)
		return leave(self, window ? S_OK : E_INVALIDARG);
	if (whole) {
		self->style = GetWindowLongPtrW(window, GWL_STYLE);
		/* Only a window of its own can cover the screen. */
		if (self->style & WS_CHILD)
			return leave(self, E_NOTIMPL);
		GetWindowRect(window, &self->place);
	}
	style = self->style;
	place = self->place;
	self->fullscreen = whole != 0;
	/* Resizing calls the window, which may ask for something here. */
	LeaveCriticalSection(&self->lock);
	if (whole && GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) {
		place = monitor.rcMonitor;
		style &= ~(LONG_PTR)WS_OVERLAPPEDWINDOW;
	}
	SetWindowLongPtrW(window, GWL_STYLE, style);
	SetWindowPos(window, HWND_TOP, place.left, place.top, place.right - place.left, place.bottom - place.top, SWP_FRAMECHANGED);
	return control_repaint(face);
}

static HRESULT WINAPI control_fullscreen(IMFVideoDisplayControl *self, WINBOOL *out)
{
	if (!out)
		return E_POINTER;
	*out = of_control(self)->fullscreen;
	return S_OK;
}

static IMFVideoDisplayControlVtbl control_table = {
	control_query, control_reference, control_release, control_size, control_ideal_size, control_set_position, control_position, control_set_mode, control_mode,
	control_set_window, control_window, control_repaint, control_image, control_set_border, control_border, control_set_preferences, control_preferences,
	control_set_fullscreen, control_fullscreen
};

HRESULT make_presenter(IMFVideoPresenter **out)
{
	presenter *const self = LocalAlloc(LPTR, sizeof *self);
	const pace pace = {.show = show, .owner = self, .left = left, .reached = reached, .skips = TRUE};
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	self->presenter.lpVtbl = &presenter_table;
	self->device.lpVtbl = &device_table;
	self->client.lpVtbl = &client_table;
	self->services.lpVtbl = &services_table;
	self->control.lpVtbl = &control_table;
	self->references = 1;
	self->source = (MFVideoNormalizedRect){0, 0, 1, 1};
	self->mode = MFVideoARMode_PreservePicture | MFVideoARMode_PreservePixel;
	InitializeCriticalSection(&self->flow);
	InitializeCriticalSection(&self->lock);
	if (FAILED(status = make_paced(&pace, NULL, &self->queue))) {
		release(self);
		return status;
	}
	*out = &self->presenter;
	return S_OK;
}
