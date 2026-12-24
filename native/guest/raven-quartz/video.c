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
