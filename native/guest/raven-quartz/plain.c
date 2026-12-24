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

/* Both versions of the interface have the same methods. */
#define WINDOWLESS(iface, member, place) \
FACE_OF(shower, iface, member, query_shower, reference_shower, release_shower) \
static HRESULT WINAPI member##_size(iface *self, LONG *width, LONG *height, LONG *across, LONG *down) \
{ \
	return native_size(of_##member(self), width, height, across, down); \
} \
static HRESULT WINAPI member##_least(iface *self, LONG *width, LONG *height) { return native_size(of_##member(self), width, height, NULL, NULL); } \
static HRESULT WINAPI member##_most(iface *self, LONG *width, LONG *height) \
{ \
	(void)self; \
	return !width || !height ? E_POINTER : (*width = GetSystemMetrics(SM_CXVIRTUALSCREEN), *height = GetSystemMetrics(SM_CYVIRTUALSCREEN), S_OK); \
} \
static HRESULT WINAPI member##_set(iface *self, place source, place target) { return set_places(of_##member(self), source, target); } \
static HRESULT WINAPI member##_get(iface *self, LPRECT source, LPRECT target) { return places(of_##member(self), source, target); } \
static HRESULT WINAPI member##_shape(iface *self, DWORD *out) { return out ? (*out = of_##member(self)->aspect, S_OK) : E_POINTER; } \
static HRESULT WINAPI member##_set_shape(iface *self, DWORD mode) { return set_shape(of_##member(self), mode); } \
static HRESULT WINAPI member##_clip(iface *self, HWND window) { return set_clip(of_##member(self), window); } \
static HRESULT WINAPI member##_repaint(iface *self, HWND window, HDC to) { return repaint(of_##member(self), window, to); } \
static HRESULT WINAPI member##_display(iface *self) { return (void)self, S_OK; } \
static HRESULT WINAPI member##_image(iface *self, BYTE **out) { return copy_image(of_##member(self), out); } \
static HRESULT WINAPI member##_set_border(iface *self, COLORREF colour) { return of_##member(self)->border = colour, S_OK; } \
static HRESULT WINAPI member##_border(iface *self, COLORREF *out) { return out ? (*out = of_##member(self)->border, S_OK) : E_POINTER; }

WINDOWLESS(IVMRWindowlessControl, plain, const LPRECT)
WINDOWLESS(IVMRWindowlessControl9, plain9, const RECT *)

/* Pictures are not drawn over a colour, so none is kept for that. */
static HRESULT WINAPI plain_set_key(IVMRWindowlessControl *self, COLORREF colour) { return (void)self, (void)colour, E_NOTIMPL; }
static HRESULT WINAPI plain_key(IVMRWindowlessControl *self, COLORREF *out) { return (void)self, (void)out, E_NOTIMPL; }

static IVMRWindowlessControlVtbl plain_table = {plain_query, plain_reference, plain_release, plain_size, plain_least, plain_most, plain_set, plain_get,
	plain_shape, plain_set_shape, plain_clip, plain_repaint, plain_display, plain_image, plain_set_border, plain_border, plain_set_key, plain_key};
static IVMRWindowlessControl9Vtbl plain9_table = {plain9_query, plain9_reference, plain9_release, plain9_size, plain9_least, plain9_most, plain9_set,
	plain9_get, plain9_shape, plain9_set_shape, plain9_clip, plain9_repaint, plain9_display, plain9_image, plain9_set_border, plain9_border};

/* ---- configuration ---- */

/* The mode is chosen once, before the renderer is connected. */
static HRESULT set_mode(shower *self, DWORD mode)
{
	if (mode != VMR9Mode_Windowed && mode != VMR9Mode_Windowless)
		return mode == VMR9Mode_Renderless ? E_NOTIMPL : E_INVALIDARG;
	if (self->filter.pins[0]->peer || (self->mode != mode && self->mode != VMR9Mode_Windowed))
		return VFW_E_WRONG_STATE;
	self->mode = mode;
	return S_OK;
}

static HRESULT set_streams(shower *self, DWORD count)
{
	if (!count || count > 16)
		return E_INVALIDARG;
	if (self->filter.pins[0]->peer)
		return VFW_E_WRONG_STATE;
	self->streams = count;
	return S_OK;
}

#define CONFIGURE(iface, compositor, member) \
FACE_OF(shower, iface, member, query_shower, reference_shower, release_shower) \
static HRESULT WINAPI member##_compositor(iface *self, compositor *given) { return (void)self, given ? E_NOTIMPL : S_OK; } \
static HRESULT WINAPI member##_set_streams(iface *self, DWORD count) { return set_streams(of_##member(self), count); } \
static HRESULT WINAPI member##_streams(iface *self, DWORD *out) { return out ? (*out = of_##member(self)->streams, S_OK) : E_POINTER; } \
static HRESULT WINAPI member##_prefer(iface *self, DWORD flags) { return of_##member(self)->preferences = flags, S_OK; } \
static HRESULT WINAPI member##_preferred(iface *self, DWORD *out) { return out ? (*out = of_##member(self)->preferences, S_OK) : E_POINTER; } \
static HRESULT WINAPI member##_set_mode(iface *self, DWORD mode) { return set_mode(of_##member(self), mode); } \
static HRESULT WINAPI member##_mode(iface *self, DWORD *out) { return out ? (*out = of_##member(self)->mode, S_OK) : E_POINTER; } \
static iface##Vtbl member##_table = {member##_query, member##_reference, member##_release, member##_compositor, member##_set_streams, member##_streams, \
	member##_prefer, member##_preferred, member##_set_mode, member##_mode};

CONFIGURE(IVMRFilterConfig, IVMRImageCompositor, config)
CONFIGURE(IVMRFilterConfig9, IVMRImageCompositor9, config9)

void set_plain_tables(shower *self)
{
	self->plain.lpVtbl = &plain_table;
	self->plain9.lpVtbl = &plain9_table;
	self->config.lpVtbl = &config_table;
	self->config9.lpVtbl = &config9_table;
}
