/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the mixing renderers' windowless mode, which draws in a window of the program, and their configuration. */
#include "video.h"

/* The headers only declare these two. */
DEFINE_GUID(IID_IVMRWindowlessControl, 0x0eb1088c, 0x4dcd, 0x46f0, 0x87, 0x8f, 0x39, 0xda, 0xe8, 0x6a, 0x51, 0xb7);
DEFINE_GUID(IID_IVMRFilterConfig, 0x9e5530c5, 0x7034, 0x48b4, 0xbb, 0x46, 0x0b, 0x8a, 0x6e, 0xfc, 0x8e, 0x36);

/* ---- drawing in the program's window ---- */

static HRESULT native_size(const shower *self, LONG *width, LONG *height, LONG *across, LONG *down)
{
	if (width)
		*width = self->width;
	if (height)
		*height = self->height;
	if (across)
		*across = self->width;
	if (down)
		*down = self->height;
	return S_OK;
}

static HRESULT set_places(shower *self, const RECT *source, const RECT *target)
{
	const RECT whole = {0, 0, self->width, self->height};
	RECT within;
	if (!source && !target)
		return E_POINTER;
	if (source && (!UnionRect(&within, &whole, source) || !EqualRect(&within, &whole)))
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (source)
		self->source = *source;
	if (target)
		self->target = *target;
	LeaveCriticalSection(&self->lock);
	draw_now(self);
	return S_OK;
}

static HRESULT places(const shower *self, RECT *source, RECT *target)
{
	if (source) {
		*source = self->source;
		if (IsRectEmpty(source))
			SetRect(source, 0, 0, self->width, self->height);
	}
	if (target)
		*target = self->target;
	return S_OK;
}

static HRESULT set_shape(shower *self, DWORD mode)
{
	if (mode != VMR_ARMODE_NONE && mode != VMR_ARMODE_LETTER_BOX)
		return E_INVALIDARG;
	self->aspect = mode;
	return S_OK;
}

static HRESULT set_clip(shower *self, HWND window)
{
	if (!IsWindow(window))
		return E_INVALIDARG;
	self->clip = window;
	return S_OK;
}

static HRESULT repaint(shower *self, HWND window, HDC to)
{
	if (!window || !to)
		return E_FAIL;
	draw(self, window, to);
	return S_OK;
}

static HRESULT copy_image(shower *self, BYTE **out)
{
	LONG size;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status = pack_picture(self, &size, NULL)))
		return status;
	if (!(*out = CoTaskMemAlloc(size)))
		return E_OUTOFMEMORY;
	return pack_picture(self, &size, *out);
}
