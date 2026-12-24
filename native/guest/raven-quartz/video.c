/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter that shows video, as the video renderer and as both mixing renderers. Each picture waits for its time,
 * and one that is late is left out when the next one is due as well. */
#include "video.h"
#include "../raven-evr/pixels.h"

/* ---- the picture ---- */

static const struct {
	const GUID *subtype;
	DWORD format;
} known[] = {
	{&MEDIASUBTYPE_RGB32, D3DFMT_X8R8G8B8}, {&MEDIASUBTYPE_ARGB32, D3DFMT_A8R8G8B8}, {&MEDIASUBTYPE_RGB24, D3DFMT_R8G8B8},
	{&MEDIASUBTYPE_RGB565, D3DFMT_R5G6B5}, {&MEDIASUBTYPE_RGB555, D3DFMT_X1R5G5B5}, {&MEDIASUBTYPE_NV12, MAKEFOURCC('N', 'V', '1', '2')},
	{&MEDIASUBTYPE_YV12, MAKEFOURCC('Y', 'V', '1', '2')}, {&MEDIASUBTYPE_IYUV, MAKEFOURCC('I', '4', '2', '0')},
	{&MEDIASUBTYPE_YUY2, MAKEFOURCC('Y', 'U', 'Y', '2')}, {&MEDIASUBTYPE_UYVY, MAKEFOURCC('U', 'Y', 'V', 'Y')}
};

static DWORD format_of(const AM_MEDIA_TYPE *type)
{
	SIZE_T index;
	for (index = 0; index < ARRAYSIZE(known); ++index)
		if (same(known[index].subtype, &type->subtype))
			return known[index].format;
	return 0;
}

BOOL shows(const AM_MEDIA_TYPE *type)
{
	const BITMAPINFOHEADER *const header = picture_of(type);
	return same(&type->majortype, &MEDIATYPE_Video) && header && header->biWidth > 0 && header->biHeight && format_of(type);
}

/* The part of the picture that the type calls visible. */
static RECT visible(const AM_MEDIA_TYPE *type, const BITMAPINFOHEADER *header)
{
	const RECT *const named = &((const VIDEOINFOHEADER *)type->pbFormat)->rcSource;
	const RECT whole = {0, 0, header->biWidth, magnitude(header->biHeight)};
	RECT part;
	return IntersectRect(&part, named, &whole) && !part.left && !part.top ? part : whole;
}

HRESULT keep_picture(shower *self, const AM_MEDIA_TYPE *type, const BYTE *bytes, LONG size)
{
	const BITMAPINFOHEADER *const header = picture_of(type);
	const RECT part = visible(type, header);
	const LONG lines = magnitude(header->biHeight);
	const DWORD format = format_of(type);
	const BOOL colours = format == D3DFMT_X8R8G8B8 || format == D3DFMT_A8R8G8B8 || format == D3DFMT_R8G8B8 || format == D3DFMT_R5G6B5 || format == D3DFMT_X1R5G5B5;
	const BOOL packed = format == MAKEFOURCC('Y', 'U', 'Y', '2') || format == MAKEFOURCC('U', 'Y', 'V', 'Y');
	const LONG stride = colours || packed ? (header->biWidth * header->biBitCount + 31) / 32 * 4 : (header->biWidth + 3) & ~3;
	picture from = {.format = format, .bytes = bytes, .width = part.right, .height = lines, .stride = stride, .high = lines >= 720};
	DWORD *image;
	HRESULT status;
	if (picture_size(format, lines, stride) > (SIZE_T)size)
		return VFW_E_BUFFER_OVERFLOW;
	/* Colours start with the last line. */
	if (colours && header->biHeight > 0) {
		from.bytes += (SIZE_T)(lines - 1) * stride;
		from.stride = -stride;
	}
	if (self->room < (SIZE_T)part.right * lines) {
		if (!(image = LocalAlloc(LMEM_FIXED, (SIZE_T)part.right * lines * sizeof *image)))
			return E_OUTOFMEMORY;
		LocalFree(self->image);
		self->image = image;
		self->room = (SIZE_T)part.right * lines;
	}
	self->width = part.right;
	self->height = part.bottom;
	status = draw_picture(&from, (BYTE *)self->image, self->width * sizeof *self->image, self->width, lines);
	self->drawn = SUCCEEDED(status);
	return status;
}

/* ---- drawing ---- */

static BITMAPINFO header_of(const shower *self, LONG height)
{
	const BITMAPINFO header = {{sizeof(BITMAPINFOHEADER), self->width, height, 1, 32, BI_RGB, self->width * magnitude(self->height) * 4, 0, 0, 0, 0}, {{0}}};
	return header;
}

/* The largest rectangle of the picture's shape in the middle of another one. */
static RECT letterbox(RECT whole, LONG width, LONG height)
{
	const LONG across = whole.right - whole.left, down = whole.bottom - whole.top;
	const LONG fitting = MulDiv(down, width, height);
	if (fitting <= across) {
		whole.left += (across - fitting) / 2;
		whole.right = whole.left + fitting;
	} else {
		const LONG lines = MulDiv(across, height, width);
		whole.top += (down - lines) / 2;
		whole.bottom = whole.top + lines;
	}
	return whole;
}

void draw(shower *self, HWND window, HDC to)
{
	const HBRUSH brush = CreateSolidBrush(self->border);
	RECT whole, target;
	int saved;
	GetClientRect(window, &whole);
	EnterCriticalSection(&self->lock);
	target = IsRectEmpty(&self->target) ? whole : self->target;
	if (self->drawn && self->aspect == VMR_ARMODE_LETTER_BOX)
		target = letterbox(target, self->width, self->height);
	saved = SaveDC(to);
	if (self->drawn) {
		const BITMAPINFO header = header_of(self, -self->height);
		RECT source = {0, 0, self->width, self->height};
		if (!IsRectEmpty(&self->source))
			source = self->source;
		StretchDIBits(to, target.left, target.top, target.right - target.left, target.bottom - target.top, source.left, source.top, source.right - source.left,
			source.bottom - source.top, self->image, &header, DIB_RGB_COLORS, SRCCOPY);
		ExcludeClipRect(to, target.left, target.top, target.right, target.bottom);
	}
	LeaveCriticalSection(&self->lock);
	/* The program draws what lies around the picture of a windowless renderer. */
	if (window == self->own)
		FillRect(to, &whole, brush);
	else if (self->drawn && !IsRectEmpty(&self->target))
		FillRect(to, &self->target, brush);
	RestoreDC(to, saved);
	DeleteObject(brush);
}

void draw_now(shower *self)
{
	const HWND window = self->mode == VMR9Mode_Windowless ? self->clip : self->own;
	HDC to;
	if (!window || !IsWindowVisible(window) || !(to = GetDC(window)))
		return;
	draw(self, window, to);
	ReleaseDC(window, to);
}

HRESULT pack_picture(shower *self, LONG *size, BYTE *out)
{
	HRESULT status = S_OK;
	LONG needs, line;
	EnterCriticalSection(&self->lock);
	needs = sizeof(BITMAPINFOHEADER) + self->width * self->height * 4;
	if (!self->drawn)
		status = E_UNEXPECTED;
	else if (out && *size < needs)
		status = E_OUTOFMEMORY;
	else if (out) {
		const BITMAPINFO header = header_of(self, self->height);
		memcpy(out, &header, sizeof header.bmiHeader);
		for (line = 0; line < self->height; ++line)
			memcpy(out + sizeof header.bmiHeader + (SIZE_T)(self->height - 1 - line) * self->width * 4, self->image + (SIZE_T)line * self->width, self->width * 4);
	}
	*size = needs;
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- samples ---- */

/* Whether the picture comes more than its own time too late, and another one was shown lately. */
static BOOL too_late(shower *self, REFERENCE_TIME stop)
{
	REFERENCE_TIME now;
	BOOL late = FALSE;
	EnterCriticalSection(&self->filter.lock);
	if (self->filter.clock && self->filter.state == State_Running) {
		IReferenceClock_GetTime(self->filter.clock, &now);
		late = now > self->filter.started + stop && GetTickCount() - self->last_shown < 200;
	}
	LeaveCriticalSection(&self->filter.lock);
	return late;
}

static void show_window_once(shower *self)
{
	if (self->auto_show && self->own && !IsWindowVisible(self->own)) {
		self->auto_show = FALSE;
		ShowWindowAsync(self->own, SW_SHOWNA);
	}
}

static HRESULT video_receive(pin *self, IMediaSample *sample)
{
	shower *const mine = (shower *)self->owner;
	REFERENCE_TIME start = 0, stop = 0;
	const HRESULT timed = IMediaSample_GetTime(sample, &start, &stop);
	const BOOL paused = mine->filter.state == State_Paused;
	BYTE *bytes;
	HRESULT status = IMediaSample_GetPointer(sample, &bytes);
	if (FAILED(status) || IMediaSample_IsPreroll(sample) == S_OK)
		return status;
	if (FAILED(timed))
		stop = mine->pace.until;
	else if (timed == S_OK && too_late(mine, stop))
		return S_OK;
	mine->pace.until = stop;
	/* The first picture of a pause is shown at once, for the others the time has to come. */
	if (!paused && SUCCEEDED(timed) && (status = wait_pace(&mine->pace, self, start)) != S_OK)
		return status;
	EnterCriticalSection(&mine->lock);
	status = keep_picture(mine, &self->type, bytes, IMediaSample_GetActualDataLength(sample));
	LeaveCriticalSection(&mine->lock);
	if (SUCCEEDED(status)) {
		show_window_once(mine);
		draw_now(mine);
		mine->last_shown = GetTickCount();
	}
	SetEvent(mine->pace.ready);
	return paused ? wait_pace(&mine->pace, self, start) : S_OK;
}

static HRESULT video_ended(pin *self) { return end_pace(&((shower *)self->owner)->pace, self), S_OK; }
static void video_flush(pin *self, BOOL begins) { flush_pace(&((shower *)self->owner)->pace, begins); }

/* ---- the pin ---- */

static BOOL video_accepts(pin *self, const AM_MEDIA_TYPE *type) { return (void)self, shows(type); }

static HRESULT video_offer(pin *self, ULONG index, AM_MEDIA_TYPE *out)
{
	(void)self;
	if (index >= ARRAYSIZE(known))
		return VFW_S_NO_MORE_ITEMS;
	out->majortype = MEDIATYPE_Video;
	out->subtype = *known[index].subtype;
	return S_OK;
}

static HRESULT video_joined(pin *self)
{
	shower *const mine = (shower *)self->owner;
	const BITMAPINFOHEADER *const header = picture_of(&self->type);
	const RECT part = visible(&self->type, header);
	mine->width = part.right;
	mine->height = part.bottom;
	mine->drawn = FALSE;
	return mine->mode == VMR9Mode_Windowless || (mine->own && IsWindow(mine->own)) ? S_OK : open_window(mine);
}

static void video_left(pin *self)
{
	shower *const mine = (shower *)self->owner;
	if (mine->own)
		ShowWindowAsync(mine->own, SW_HIDE);
	EnterCriticalSection(&mine->lock);
	LocalFree(mine->image);
	mine->image = NULL;
	mine->room = 0;
	mine->drawn = FALSE;
	LeaveCriticalSection(&mine->lock);
}

static const pin_class video_pin = {.accepts = video_accepts, .offer = video_offer, .joined = video_joined, .left = video_left, .receive = video_receive,
	.ended = video_ended, .flush = video_flush};

/* ---- running ---- */

static HRESULT video_pause(filter *self) { return begin_pace(&((shower *)self)->pace, self->pins[0]), S_OK; }
static HRESULT video_change(filter *self) { return change_pace(&((shower *)self)->pace), S_OK; }
static HRESULT video_run(filter *self, REFERENCE_TIME start) { return (void)start, video_change(self); }
static HRESULT video_settled(filter *self, DWORD timeout) { return settle_pace(&((shower *)self)->pace, timeout); }

/* ---- the filter ---- */

ULONG reference_shower(shower *self) { return reference_filter(&self->filter); }
ULONG release_shower(shower *self) { return release_filter(&self->filter); }
HRESULT query_shower(shower *self, REFIID iid, void **out) { return query_filter(&self->filter, iid, out); }

FACE_OF(shower, IAMFilterMiscFlags, flags, query_shower, reference_shower, release_shower)
static ULONG WINAPI flags_get(IAMFilterMiscFlags *self) { return (void)self, AM_FILTER_MISC_FLAGS_IS_RENDERER; }
static IAMFilterMiscFlagsVtbl flags_table = {flags_query, flags_reference, flags_release, flags_get};

static HRESULT video_query(filter *self, REFIID iid, void **out)
{
	shower *const mine = (shower *)self;
	const BOOL nine = same(&self->identity, &CLSID_VideoMixingRenderer9);
	const BOOL seven = same(&self->identity, &CLSID_VideoMixingRenderer) || same(&self->identity, &CLSID_VideoRendererDefault);
	if (same(iid, &IID_IVideoWindow))
		*out = &mine->window;
	else if (same(iid, &IID_IBasicVideo) || same(iid, &IID_IBasicVideo2))
		*out = &mine->basic;
	else if (same(iid, &IID_IAMFilterMiscFlags))
		*out = &mine->flags;
	/* The interface of the windowless mode is there only in that mode. */
	else if (seven && same(iid, &IID_IVMRWindowlessControl) && mine->mode == VMR9Mode_Windowless)
		*out = &mine->plain;
	else if (nine && same(iid, &IID_IVMRWindowlessControl9) && mine->mode == VMR9Mode_Windowless)
		*out = &mine->plain9;
	else if (seven && same(iid, &IID_IVMRFilterConfig))
		*out = &mine->config;
	else if (nine && same(iid, &IID_IVMRFilterConfig9))
		*out = &mine->config9;
	else
		return same(iid, &IID_IMediaSeeking) || same(iid, &IID_IMediaPosition) ? IUnknown_QueryInterface(mine->seeking, iid, out) : E_NOINTERFACE;
	reference_filter(self);
	return S_OK;
}

static void video_destroy(filter *self)
{
	shower *const mine = (shower *)self;
	close_window(mine);
	LocalFree(mine->image);
	if (mine->seeking)
		IUnknown_Release(mine->seeking);
	close_pacer(&mine->pace);
	DeleteCriticalSection(&mine->lock);
}

static const filter_class video_class = {.pause = video_pause, .run = video_run, .hold = video_change, .stop = video_change, .settled = video_settled,
	.query = video_query, .destroy = video_destroy};

HRESULT make_video_renderer(REFCLSID identity, REFIID iid, void **out)
{
	shower *const made = (shower *)make_filter(sizeof *made, identity, &video_class);
	const BOOL mixes = same(identity, &CLSID_VideoMixingRenderer) || same(identity, &CLSID_VideoMixingRenderer9);
	pin *input;
	if (!made)
		return E_OUTOFMEMORY;
	made->flags.lpVtbl = &flags_table;
	set_window_tables(made);
	set_plain_tables(made);
	InitializeCriticalSection(&made->lock);
	open_pacer(&made->pace, &made->filter);
	made->mode = VMR9Mode_Windowed;
	made->auto_show = TRUE;
	made->streams = 4;
	if ((input = add_pin(&made->filter, sizeof *input, PINDIR_INPUT, mixes ? L"VMR Input0" : L"In", &video_pin)))
		make_pass_through((IUnknown *)&made->filter.face, &input->face, &made->seeking);
	return hand_over(&made->filter, iid, out);
}
