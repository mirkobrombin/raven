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

static BOOL covers(const RECT *place, UINT32 width, UINT32 height)
{
	return place->left >= 0 && place->top >= 0 && place->left < place->right && place->top < place->bottom && (UINT32)place->right <= width &&
		(UINT32)place->bottom <= height;
}

static HRESULT copy_to_texture(canvas *self, ID3D11Texture2D *texture, const RECT *from, const RECT *wanted, UINT32 border)
{
	D3D11_TEXTURE2D_DESC desc;
	ID3D11Texture2D_GetDesc(texture, &desc);
	const RECT whole = {0, 0, (LONG)desc.Width, (LONG)desc.Height}, place = wanted ? *wanted : whole;
	const BOOL red_first = desc.Format >= DXGI_FORMAT_R8G8B8A8_TYPELESS && desc.Format <= DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
	ID3D11Device *device;
	ID3D11DeviceContext *context;
	if (!red_first && desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_B8G8R8X8_UNORM && !(desc.Format >=
		DXGI_FORMAT_B8G8R8A8_TYPELESS && desc.Format <= DXGI_FORMAT_B8G8R8X8_UNORM_SRGB))
		return MF_E_INVALIDMEDIATYPE;
	if (!covers(&place, desc.Width, desc.Height) || desc.SampleDesc.Count != 1 || desc.Usage != D3D11_USAGE_DEFAULT)
		return E_INVALIDARG;
	const UINT32 stride = (UINT32)(place.right - place.left) * 4;
	BYTE *const rows = grab((SIZE_T)stride * (place.bottom - place.top));
	if (!rows)
		return E_OUTOFMEMORY;
	draw_rows(self, from, &place, border, red_first, rows, stride);
	const D3D11_BOX box = {(UINT)place.left, (UINT)place.top, 0, (UINT)place.right, (UINT)place.bottom, 1};
	ID3D11Texture2D_GetDevice(texture, &device);
	ID3D11Device_GetImmediateContext(device, &context);
	ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource *)texture, 0, &box, rows, stride, 0);
	ID3D11DeviceContext_Release(context);
	ID3D11Device_Release(device);
	drop(rows);
	return S_OK;
}

static HRESULT copy_to_bitmap(canvas *self, IWICBitmap *bitmap, const RECT *from, const RECT *wanted, UINT32 border)
{
	UINT width = 0, height = 0, stride = 0, size = 0;
	IWICBitmapLock *lock;
	BYTE *bytes;
	HRESULT status = IWICBitmap_GetSize(bitmap, &width, &height);
	const RECT whole = {0, 0, (LONG)width, (LONG)height}, place = wanted ? *wanted : whole;
	if (FAILED(status) || !covers(&place, width, height))
		return FAILED(status) ? status : E_INVALIDARG;
	const WICRect area = {place.left, place.top, place.right - place.left, place.bottom - place.top};
	if (FAILED(status = IWICBitmap_Lock(bitmap, &area, WICBitmapLockWrite, &lock)))
		return status;
	if (SUCCEEDED(status = IWICBitmapLock_GetStride(lock, &stride)) && SUCCEEDED(status = IWICBitmapLock_GetDataPointer(lock, &size, &bytes))) {
		if (stride < (UINT)area.Width * 4 || size < (UINT)(area.Height - 1) * stride + (UINT)area.Width * 4)
			status = MF_E_INVALIDMEDIATYPE;
		else
			draw_rows(self, from, &place, border, FALSE, bytes, stride);
	}
	IWICBitmapLock_Release(lock);
	return status;
}

HRESULT copy_picture(canvas *self, IUnknown *surface, const MFVideoNormalizedRect *part, const RECT *place, const MFARGB *border)
{
	static const MFVideoNormalizedRect all = {0, 0, 1, 1};
	const UINT32 around = border ? (UINT32)border->rgbAlpha << 24 | (UINT32)border->rgbRed << 16 | (UINT32)border->rgbGreen << 8 | border->rgbBlue : 0xff000000u;
	ID3D11Texture2D *texture;
	IWICBitmap *bitmap;
	RECT from;
	HRESULT status;
	EnterCriticalSection(&self->guard);
	if (!self->any)
		status = MF_E_INVALIDREQUEST;
	else if (!part_of(self, part ? part : &all, &from))
		status = E_INVALIDARG;
	else if (SUCCEEDED(status = IUnknown_QueryInterface(surface, &IID_ID3D11Texture2D, (void **)&texture))) {
		status = copy_to_texture(self, texture, &from, place, around);
		ID3D11Texture2D_Release(texture);
	} else if (SUCCEEDED(status = IUnknown_QueryInterface(surface, &IID_IWICBitmap, (void **)&bitmap))) {
		status = copy_to_bitmap(self, bitmap, &from, place, around);
		IWICBitmap_Release(bitmap);
	}
	LeaveCriticalSection(&self->guard);
	return status;
}
