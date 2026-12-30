/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The picture of the film: kept as it comes, then painted in the program's window or copied into its texture or bitmap. */
#include "engine.h"

void make_canvas(canvas *self, HWND window, BOOL alpha)
{
	InitializeCriticalSection(&self->guard);
	self->window = window;
	self->alpha = alpha;
	self->part.right = self->part.bottom = 1;
	self->border.rgbAlpha = 255;
}

void free_canvas(canvas *self)
{
	DeleteCriticalSection(&self->guard);
	drop(self->pixels);
}

HRESULT size_canvas(canvas *self, UINT32 width, UINT32 height, UINT32 shown)
{
	const UINT64 size = (UINT64)width * height * 4;
	HRESULT status = S_OK;
	if (width > 16384 || height > 16384)
		return MF_E_INVALIDMEDIATYPE;
	EnterCriticalSection(&self->guard);
	self->any = self->fresh = FALSE;
	self->width = self->height = 0;
	self->count = 0;
	if (size > self->room) {
		drop(self->pixels);
		self->pixels = grab((SIZE_T)size);
		self->room = self->pixels ? (UINT32)size : 0;
		status = self->pixels ? S_OK : E_OUTOFMEMORY;
	}
	if (SUCCEEDED(status)) {
		self->width = width;
		self->height = height;
		self->shown = shown ? shown : width;
	}
	LeaveCriticalSection(&self->guard);
	return status;
}

void put_picture(canvas *self, const BYTE *pixels, DWORD size, LONGLONG time)
{
	EnterCriticalSection(&self->guard);
	const UINT32 count = self->width * self->height;
	if (count && size / 4 >= count) {
		CopyMemory(self->pixels, pixels, (SIZE_T)count * 4);
		/* A film without transparency says nothing in the fourth byte. */
		for (UINT32 index = 0; !self->alpha && index < count; ++index)
			((UINT32 *)self->pixels)[index] |= 0xff000000u;
		self->time = time;
		self->any = self->fresh = TRUE;
		++self->count;
	}
	LeaveCriticalSection(&self->guard);
}

/* The pixels of the film a part of it covers. */
static BOOL part_of(const canvas *self, const MFVideoNormalizedRect *part, RECT *out)
{
	if (!(part->left >= 0 && part->top >= 0 && part->right <= 1 && part->bottom <= 1 && part->left < part->right && part->top < part->bottom))
		return FALSE;
	out->left = (LONG)(part->left * self->width);
	out->top = (LONG)(part->top * self->height);
	out->right = (LONG)(part->right * self->width + 0.5f);
	out->bottom = (LONG)(part->bottom * self->height + 0.5f);
	return out->left < out->right && out->top < out->bottom;
}

/* The film keeps its shape: the largest area of that shape in the middle of the place. */
static RECT fit(const canvas *self, const RECT *from, const RECT *place)
{
	const LONGLONG wide = (LONGLONG)(from->right - from->left) * self->shown, high = (LONGLONG)(from->bottom - from->top) * self->width;
	const LONG width = place->right - place->left, height = place->bottom - place->top;
	RECT inner = *place;
	if (wide * height > high * width) {
		const LONG used = max((LONG)(high * width / wide), 1);
		inner.top += (height - used) / 2;
		inner.bottom = inner.top + used;
	} else {
		const LONG used = max((LONG)(wide * height / high), 1);
		inner.left += (width - used) / 2;
		inner.right = inner.left + used;
	}
	return inner;
}

static void fill(HDC target, HBRUSH brush, LONG left, LONG top, LONG right, LONG bottom)
{
	const RECT area = {left, top, right, bottom};
	if (left < right && top < bottom)
		FillRect(target, &area, brush);
}

void paint_canvas(canvas *self)
{
	RECT place, from, inner;
	HDC target;
	EnterCriticalSection(&self->guard);
	const HWND window = self->window;
	if (window && self->any && (self->placed ? (place = self->place, TRUE) : GetClientRect(window, &place)) && place.left < place.right &&
		place.top < place.bottom && part_of(self, &self->part, &from) && (target = GetDC(window))) {
		const BITMAPINFO info = {{sizeof info.bmiHeader, (LONG)self->width, -(LONG)self->height, 1, 32, BI_RGB}};
		const HBRUSH brush = CreateSolidBrush(RGB(self->border.rgbRed, self->border.rgbGreen, self->border.rgbBlue));
		inner = fit(self, &from, &place);
		fill(target, brush, place.left, place.top, place.right, inner.top);
		fill(target, brush, place.left, inner.bottom, place.right, place.bottom);
		fill(target, brush, place.left, inner.top, inner.left, inner.bottom);
		fill(target, brush, inner.right, inner.top, place.right, inner.bottom);
		SetStretchBltMode(target, HALFTONE);
		StretchDIBits(target, inner.left, inner.top, inner.right - inner.left, inner.bottom - inner.top, from.left, from.top, from.right - from.left,
			from.bottom - from.top, self->pixels, &info, DIB_RGB_COLORS, SRCCOPY);
		DeleteObject(brush);
		ReleaseDC(window, target);
	}
	LeaveCriticalSection(&self->guard);
}

HRESULT place_canvas(canvas *self, const MFVideoNormalizedRect *part, const RECT *place, const MFARGB *border)
{
	RECT from;
	HRESULT status = S_OK;
	EnterCriticalSection(&self->guard);
	if (part && self->width && !part_of(self, part, &from))
		status = E_INVALIDARG;
	else {
		if (part)
			self->part = *part;
		if (place) {
			self->place = *place;
			self->placed = TRUE;
		}
		if (border)
			self->border = *border;
	}
	LeaveCriticalSection(&self->guard);
	if (SUCCEEDED(status))
		paint_canvas(self);
	return status;
}

/* ---- Copies ---- */

static UINT32 mix(UINT32 first, UINT32 second, UINT32 share)
{
	const UINT32 even = ((first & 0xff00ff) * (256 - share) + (second & 0xff00ff) * share) >> 8 & 0xff00ff;
	const UINT32 odd = ((first >> 8 & 0xff00ff) * (256 - share) + (second >> 8 & 0xff00ff) * share) & 0xff00ff00u;
	return even | odd;
}

/* One pixel of the film between its four neighbours, at a place in 65536ths of a pixel. */
static UINT32 pixel_at(const canvas *self, const RECT *from, LONGLONG x, LONGLONG y)
{
	const LONG last_x = from->right - 1, last_y = from->bottom - 1;
	const LONG left = max((LONG)(x >> 16), from->left), top = max((LONG)(y >> 16), from->top);
	const UINT32 *const row = (const UINT32 *)self->pixels + (SIZE_T)min(top, last_y) * self->width;
	const UINT32 *const below = (const UINT32 *)self->pixels + (SIZE_T)min(top + 1, last_y) * self->width;
	const UINT32 across = x < 0 ? 0 : (UINT32)(x >> 8 & 0xff), down = y < 0 ? 0 : (UINT32)(y >> 8 & 0xff);
	const LONG near_x = min(left, last_x), far_x = min(left + 1, last_x);
	return mix(mix(row[near_x], row[far_x], across), mix(below[near_x], below[far_x], across), down);
}

/* The place as rows of pixels: the film in the middle and the border around it. */
static void draw_rows(const canvas *self, const RECT *from, const RECT *place, UINT32 border, BOOL red_first, BYTE *out, UINT32 stride)
{
	const RECT inner = fit(self, from, place);
	const LONGLONG step_x = ((LONGLONG)(from->right - from->left) << 16) / (inner.right - inner.left);
	const LONGLONG step_y = ((LONGLONG)(from->bottom - from->top) << 16) / (inner.bottom - inner.top);
	for (LONG y = place->top; y < place->bottom; ++y) {
		UINT32 *const row = (UINT32 *)(out + (SIZE_T)(y - place->top) * stride);
		const BOOL inside = y >= inner.top && y < inner.bottom;
		const LONGLONG at_y = ((LONGLONG)from->top << 16) + (y - inner.top) * step_y + (step_y - 65536) / 2;
		for (LONG x = place->left; x < place->right; ++x) {
			UINT32 pixel = border;
			if (inside && x >= inner.left && x < inner.right)
				pixel = pixel_at(self, from, ((LONGLONG)from->left << 16) + (x - inner.left) * step_x + (step_x - 65536) / 2, at_y);
			row[x - place->left] = red_first ? (pixel & 0xff00ff00u) | (pixel >> 16 & 0xff) | (pixel & 0xff) << 16 : pixel;
		}
	}
}
