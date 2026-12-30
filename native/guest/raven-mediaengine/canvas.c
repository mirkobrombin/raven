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
