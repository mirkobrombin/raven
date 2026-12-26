/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The pictures of a film, drawn into DirectDraw surfaces. */
#include "amstream.h"
#include "../raven-quartz/frame.h"

typedef struct {
	channel channel;
	IDirectDrawMediaStream face;
	IDirectDraw *directdraw;
	/* What the program asked for; all of it zero before. */
	DDPIXELFORMAT format;
	LONG width, height;
	IDirectDrawPalette *palette;
	DWORD *image;
	SIZE_T room;
	/* The nearest entry of `shades` for each colour of 12 bits. */
	PALETTEENTRY shades[256];
	BYTE nearest[4096];
	BOOL matched;
} pictures;

typedef struct {
	sample sample;
	IDirectDrawSurface *surface;
	RECT part;
} picture_sample;

CHANNEL_FACE(pictures, IDirectDrawMediaStream, face)
SAMPLE_FACE(IDirectDrawStreamSample, shot)

static const DDPIXELFORMAT usual = {.dwSize = sizeof usual, .dwFlags = DDPF_RGB, .dwRGBBitCount = 32, .dwRBitMask = 0xff0000, .dwGBitMask = 0xff00,
	.dwBBitMask = 0xff};

/* ---- drawing ---- */

/* The colours of the surface, or those of the stream when it has none. */
static HRESULT match_palette(pictures *self, IDirectDrawSurface *surface)
{
	PALETTEENTRY shades[256];
	IDirectDrawPalette *palette = NULL;
	UINT colour, index;
	HRESULT status;
	if (FAILED(IDirectDrawSurface_GetPalette(surface, &palette)) || !palette) {
		if (!(palette = self->palette))
			return DDERR_NOPALETTEATTACHED;
		IDirectDrawPalette_AddRef(palette);
	}
	status = IDirectDrawPalette_GetEntries(palette, 0, 0, ARRAYSIZE(shades), shades);
	IDirectDrawPalette_Release(palette);
	if (FAILED(status) || (self->matched && !memcmp(shades, self->shades, sizeof shades)))
		return status;
	memcpy(self->shades, shades, sizeof shades);
	for (colour = 0; colour < ARRAYSIZE(self->nearest); ++colour) {
		const int red = (colour >> 8) * 17, green = (colour >> 4 & 15) * 17, blue = (colour & 15) * 17;
		int best = INT_MAX;
		for (index = 0; index < ARRAYSIZE(shades); ++index) {
			const int r = shades[index].peRed - red, g = shades[index].peGreen - green, b = shades[index].peBlue - blue;
			const int distance = r * r * 3 + g * g * 6 + b * b;
			if (distance < best) {
				best = distance;
				self->nearest[colour] = (BYTE)index;
			}
		}
	}
	self->matched = TRUE;
	return S_OK;
}

/* Puts the eight bits of a colour where the mask has them. */
static DWORD place(DWORD value, DWORD mask)
{
	DWORD low = mask & (0 - mask);
	return mask ? (DWORD)((ULONGLONG)value * (mask / low) / 255) * low : 0;
}

static void write_line(const pictures *self, const DDPIXELFORMAT *format, const DWORD *from, BYTE *to, LONG width)
{
	const DWORD bytes = format->dwRGBBitCount / 8;
	LONG x;
	if (format->dwFlags & DDPF_PALETTEINDEXED8) {
		for (x = 0; x < width; ++x)
			to[x] = self->nearest[(from[x] >> 12 & 0xf00) | (from[x] >> 8 & 0xf0) | (from[x] >> 4 & 0xf)];
		return;
	}
	if (bytes == 4 && format->dwRBitMask == usual.dwRBitMask && format->dwGBitMask == usual.dwGBitMask && format->dwBBitMask == usual.dwBBitMask) {
		memcpy(to, from, (SIZE_T)width * 4);
		return;
	}
	for (x = 0; x < width; ++x, to += bytes) {
		const DWORD value = place(from[x] >> 16 & 0xff, format->dwRBitMask) | place(from[x] >> 8 & 0xff, format->dwGBitMask) |
			place(from[x] & 0xff, format->dwBBitMask) | (format->dwFlags & DDPF_ALPHAPIXELS ? format->dwRGBAlphaBitMask : 0);
		memcpy(to, &value, bytes);
	}
}

static HRESULT draw_shot(pictures *self, picture_sample *to, const picture *from)
{
	const LONG width = to->part.right - to->part.left, height = to->part.bottom - to->part.top;
	DDSURFACEDESC lines = {.dwSize = sizeof lines};
	HRESULT status;
	LONG y;
	if (self->room < (SIZE_T)width * height) {
		LocalFree(self->image);
		self->room = 0;
		if (!(self->image = LocalAlloc(LMEM_FIXED, (SIZE_T)width * height * sizeof *self->image)))
			return E_OUTOFMEMORY;
		self->room = (SIZE_T)width * height;
	}
	if (FAILED(status = draw_picture(from, (BYTE *)self->image, width * sizeof *self->image, width, height)))
		return status;
	if (IDirectDrawSurface_IsLost(to->surface) == DDERR_SURFACELOST)
		IDirectDrawSurface_Restore(to->surface);
	if (FAILED(status = IDirectDrawSurface_Lock(to->surface, &to->part, &lines, DDLOCK_WAIT, NULL)))
		return status;
	if (lines.ddpfPixelFormat.dwFlags & DDPF_PALETTEINDEXED8)
		status = match_palette(self, to->surface);
	else if (!(lines.ddpfPixelFormat.dwFlags & DDPF_RGB) || lines.ddpfPixelFormat.dwRGBBitCount < 16)
		status = DDERR_INVALIDPIXELFORMAT;
	for (y = 0; SUCCEEDED(status) && y < height; ++y)
		write_line(self, &lines.ddpfPixelFormat, self->image + (SIZE_T)y * width, (BYTE *)lines.lpSurface + (LONG_PTR)y * lines.lPitch, width);
	IDirectDrawSurface_Unlock(to->surface, NULL);
	return status;
}

/* ---- the stream ---- */

static BOOL accepts(channel *self, const AM_MEDIA_TYPE *type)
{
	const pictures *const mine = (const pictures *)self;
	const BITMAPINFOHEADER *const header = picture_of(type);
	return shows(type) && (!mine->width || mine->width == header->biWidth) && (!mine->height || mine->height == magnitude(header->biHeight));
}

static HRESULT offer(channel *self, ULONG index, AM_MEDIA_TYPE *out) { return (void)self, (void)index, (void)out, VFW_S_NO_MORE_ITEMS; }

static HRESULT fill(channel *self, sample *to, IMediaSample *from, STREAM_TIME start, STREAM_TIME end, LONG *used)
{
	picture shown;
	RECT part;
	BYTE *bytes;
	HRESULT status = IMediaSample_GetPointer(from, &bytes);
	*used = IMediaSample_GetActualDataLength(from);
	if (FAILED(status) || FAILED(status = frame_of(&self->pin->type, bytes, *used, &shown, &part)))
		return status;
	to->start = start;
	to->end = end;
	return draw_shot((pictures *)self, (picture_sample *)to, &shown);
}

static HRESULT finish(sample *to) { return (void)to, S_FALSE; }

/* ---- samples ---- */

static HRESULT WINAPI shot_surface(IDirectDrawStreamSample *self, IDirectDrawSurface **out, RECT *part)
{
	picture_sample *const mine = (picture_sample *)self;
	if (out) {
		*out = mine->surface;
		IDirectDrawSurface_AddRef(*out);
	}
	if (part)
		*part = mine->part;
	return S_OK;
}
static HRESULT WINAPI shot_set_part(IDirectDrawStreamSample *self, const RECT *part)
{
	picture_sample *const mine = (picture_sample *)self;
	DDSURFACEDESC about = {.dwSize = sizeof about};
	HRESULT status;
	if (!part)
		return E_POINTER;
	if (FAILED(status = IDirectDrawSurface_GetSurfaceDesc(mine->surface, &about)))
		return status;
	if (part->left < 0 || part->top < 0 || part->left >= part->right || part->top >= part->bottom || part->right > (LONG)about.dwWidth ||
		part->bottom > (LONG)about.dwHeight)
		return E_INVALIDARG;
	mine->part = *part;
	return S_OK;
}
static IDirectDrawStreamSampleVtbl shot_table = {shot_query, shot_reference, shot_release, shot_stream, shot_times, shot_set_times, shot_update, shot_status,
	shot_surface, shot_set_part};

static void drop_shot(sample *self) { IDirectDrawSurface_Release(((picture_sample *)self)->surface); }

static HRESULT need_directdraw(pictures *self)
{
	HRESULT (WINAPI *create)(GUID *, IDirectDraw **, IUnknown *);
	HMODULE library;
	HRESULT status;
	if (self->directdraw)
		return S_OK;
	if (!(library = LoadLibraryW(L"ddraw.dll")) || !(create = (void *)GetProcAddress(library, "DirectDrawCreate")))
		return E_FAIL;
	if (SUCCEEDED(status = create(NULL, &self->directdraw, NULL)))
		status = IDirectDraw_SetCooperativeLevel(self->directdraw, NULL, DDSCL_NORMAL);
	return status;
}

/* What a surface for the stream looks like. */
static HRESULT describe(const pictures *self, DDSURFACEDESC *out)
{
	const BITMAPINFOHEADER *const header = self->channel.pin && self->channel.pin->peer ? picture_of(&self->channel.pin->type) : NULL;
	if (!header)
		return MS_E_NOSTREAM;
	memset(out, 0, sizeof *out);
	out->dwSize = sizeof *out;
	out->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
	out->dwWidth = header->biWidth;
	out->dwHeight = magnitude(header->biHeight);
	out->ddpfPixelFormat = self->format.dwSize ? self->format : usual;
	out->ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
	return S_OK;
}

static HRESULT make_surface(pictures *self, IDirectDrawSurface **out)
{
	DDSURFACEDESC about;
	HRESULT status = describe(self, &about);
	if (FAILED(status) || FAILED(status = need_directdraw(self)))
		return status;
	if (SUCCEEDED(status = IDirectDraw_CreateSurface(self->directdraw, &about, out, NULL)) && self->palette)
		IDirectDrawSurface_SetPalette(*out, self->palette);
	return status;
}

static HRESULT make_shot(pictures *self, IDirectDrawSurface *surface, const RECT *part, IDirectDrawStreamSample **out)
{
	picture_sample *made;
	DDSURFACEDESC about = {.dwSize = sizeof about};
	HRESULT status = S_OK;
	*out = NULL;
	if (surface)
		IDirectDrawSurface_AddRef(surface);
	else if (part)
		return E_INVALIDARG;
	else if (FAILED(status = make_surface(self, &surface)))
		return status;
	if (FAILED(status = IDirectDrawSurface_GetSurfaceDesc(surface, &about)) || !(made = LocalAlloc(LPTR, sizeof *made))) {
		IDirectDrawSurface_Release(surface);
		return FAILED(status) ? status : E_OUTOFMEMORY;
	}
	begin_sample(&made->sample, &shot_table, &self->channel, drop_shot);
	made->surface = surface;
	SetRect(&made->part, 0, 0, about.dwWidth, about.dwHeight);
	if (part && FAILED(status = shot_set_part((IDirectDrawStreamSample *)made, part)))
		release_sample(&made->sample);
	else
		*out = (IDirectDrawStreamSample *)made;
	return status;
}

static HRESULT make_sample(channel *self, DWORD flags, IStreamSample **out)
{
	(void)flags;
	return make_shot((pictures *)self, NULL, NULL, (IDirectDrawStreamSample **)out);
}

/* ---- IDirectDrawMediaStream ---- */

static HRESULT WINAPI face_format(IDirectDrawMediaStream *self, DDSURFACEDESC *now, IDirectDrawPalette **palette, DDSURFACEDESC *wanted, DWORD *flags)
{
	pictures *const mine = of_face(self);
	DDSURFACEDESC about;
	const HRESULT status = describe(mine, &about);
	if (FAILED(status))
		return status;
	if (now) {
		if (now->dwSize != sizeof *now)
			return E_INVALIDARG;
		*now = about;
	}
	if (wanted) {
		if (wanted->dwSize != sizeof *wanted)
			return E_INVALIDARG;
		*wanted = about;
	}
	if (palette && (*palette = mine->palette))
		IDirectDrawPalette_AddRef(*palette);
	if (flags)
		*flags = 0;
	return S_OK;
}
static HRESULT WINAPI face_set_format(IDirectDrawMediaStream *self, const DDSURFACEDESC *wanted, IDirectDrawPalette *palette)
{
	pictures *const mine = of_face(self);
	const DDPIXELFORMAT *const format = wanted ? &wanted->ddpfPixelFormat : NULL;
	DDSURFACEDESC now;
	const BOOL joined = SUCCEEDED(describe(mine, &now));
	if (!wanted)
		return E_POINTER;
	if (wanted->dwSize != sizeof *wanted)
		return E_INVALIDARG;
	if (wanted->dwFlags & DDSD_PIXELFORMAT && (format->dwSize != sizeof *format || !(format->dwFlags & DDPF_RGB) || (format->dwRGBBitCount != 8 &&
		format->dwRGBBitCount != 16 && format->dwRGBBitCount != 24 && format->dwRGBBitCount != 32)))
		return DDERR_INVALIDSURFACETYPE;
	/* A film that is joined to the stream has its size already. */
	if (joined && ((wanted->dwFlags & DDSD_WIDTH && wanted->dwWidth != now.dwWidth) || (wanted->dwFlags & DDSD_HEIGHT && wanted->dwHeight != now.dwHeight)))
		return DDERR_INVALIDSURFACETYPE;
	if (wanted->dwFlags & DDSD_PIXELFORMAT)
		mine->format = *format;
	if (wanted->dwFlags & DDSD_WIDTH)
		mine->width = wanted->dwWidth;
	if (wanted->dwFlags & DDSD_HEIGHT)
		mine->height = wanted->dwHeight;
	if (palette) {
		IDirectDrawPalette_AddRef(palette);
		if (mine->palette)
			IDirectDrawPalette_Release(mine->palette);
		mine->palette = palette;
	}
	return S_OK;
}
static HRESULT WINAPI face_directdraw(IDirectDrawMediaStream *self, IDirectDraw **out)
{
	if (!out)
		return E_POINTER;
	if ((*out = of_face(self)->directdraw))
		IDirectDraw_AddRef(*out);
	return S_OK;
}
static HRESULT WINAPI face_set_directdraw(IDirectDrawMediaStream *self, IDirectDraw *directdraw)
{
	pictures *const mine = of_face(self);
	if (directdraw)
		IDirectDraw_AddRef(directdraw);
	if (mine->directdraw)
		IDirectDraw_Release(mine->directdraw);
	mine->directdraw = directdraw;
	return S_OK;
}
static HRESULT WINAPI face_sample(IDirectDrawMediaStream *self, IDirectDrawSurface *surface, const RECT *part, DWORD flags, IDirectDrawStreamSample **out)
{
	return (void)flags, out ? make_shot(of_face(self), surface, part, out) : E_POINTER;
}
static HRESULT WINAPI face_frame_time(IDirectDrawMediaStream *self, STREAM_TIME *out)
{
	const pin *const input = of_face(self)->channel.pin;
	if (!out)
		return E_POINTER;
	if (!input || !input->peer)
		return MS_E_NOSTREAM;
	*out = ((const VIDEOINFOHEADER *)input->type.pbFormat)->AvgTimePerFrame;
	return S_OK;
}
static IDirectDrawMediaStreamVtbl face_table = {face_query, face_reference, face_release, face_film, face_about, face_same, face_allocate, face_share,
	face_end, face_format, face_set_format, face_directdraw, face_set_directdraw, face_sample, face_frame_time};

static HRESULT query(channel *self, REFIID iid, void **out)
{
	if (!same(iid, &IID_IUnknown) && !same(iid, &IID_IMediaStream) && !same(iid, &IID_IDirectDrawMediaStream))
		return E_NOINTERFACE;
	*out = &((pictures *)self)->face;
	reference_channel(self);
	return S_OK;
}

static void destroy(channel *self)
{
	pictures *const mine = (pictures *)self;
	if (mine->palette)
		IDirectDrawPalette_Release(mine->palette);
	if (mine->directdraw)
		IDirectDraw_Release(mine->directdraw);
	LocalFree(mine->image);
}

static const channel_class picture_class = {accepts, offer, fill, finish, make_sample, query, destroy};

HRESULT make_picture_channel(IUnknown *directdraw, REFGUID purpose, STREAM_TYPE type, channel **out)
{
	pictures *const made = LocalAlloc(LPTR, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	begin_channel(&made->channel, &picture_class, purpose, type);
	made->face.lpVtbl = &face_table;
	if (directdraw && FAILED(IUnknown_QueryInterface(directdraw, &IID_IDirectDraw, (void **)&made->directdraw))) {
		release_channel(&made->channel);
		return E_NOINTERFACE;
	}
	*out = &made->channel;
	return S_OK;
}
