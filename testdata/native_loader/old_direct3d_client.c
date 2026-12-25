/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Direct3D before its eighth version: the four interfaces of the device, their states and objects, and what they draw, as Windows' own library
 * answers with the device that draws without a card. */
#define COBJMACROS
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "old_direct3d_answers.inc"
#endif

enum { SIDE = 64 };

static HWND window;
static IDirectDraw7 *draw;
static IDirect3D7 *space;
static IDirectDrawSurface7 *target, *depth;
static IDirect3DDevice7 *device;

static int left(void *face) { return face ? (int)IUnknown_Release((IUnknown *)face) : -1; }
static DWORD bits(float value) { return *(DWORD *)&value; }
static int thousand(float value) { return (int)(value * 1000 + (value < 0 ? -0.5f : 0.5f)); }

/* The colour of a place, in steps wide enough for two ways of rounding. */
static void look(const char *name, int x, int y)
{
	DDSURFACEDESC2 about = {.dwSize = sizeof about};
	const HRESULT status = IDirectDrawSurface7_Lock(target, NULL, &about, DDLOCK_WAIT | DDLOCK_READONLY, NULL);
	if (FAILED(status)) {
		note(" %s %x", name, (int)status);
		return;
	}
	const DWORD color = *(const DWORD *)((const BYTE *)about.lpSurface + y * about.lPitch + x * 4);
	IDirectDrawSurface7_Unlock(target, NULL);
	int levels[3];
	for (int part = 0; part < 3; ++part)
		levels[part] = ((int)(color >> (16 - part * 8) & 255) + 8) / 17;
	note(" %s %d,%d,%d", name, levels[0], levels[1], levels[2]);
}

static IDirectDrawSurface7 *surface(DWORD caps, DWORD width, DWORD height, DWORD levels, DWORD bit_count, DWORD red, DWORD green, DWORD blue, DWORD alpha)
{
	DDSURFACEDESC2 about = {.dwSize = sizeof about, .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT, .dwWidth = width, .dwHeight = height, .ddsCaps.dwCaps = caps | DDSCAPS_SYSTEMMEMORY};
	about.ddpfPixelFormat = (DDPIXELFORMAT){.dwSize = sizeof(DDPIXELFORMAT), .dwFlags = caps & DDSCAPS_ZBUFFER ? DDPF_ZBUFFER : DDPF_RGB | (alpha ? DDPF_ALPHAPIXELS : 0)};
	about.ddpfPixelFormat.dwRGBBitCount = bit_count;
	about.ddpfPixelFormat.dwRBitMask = red;
	about.ddpfPixelFormat.dwGBitMask = green;
	about.ddpfPixelFormat.dwBBitMask = blue;
	about.ddpfPixelFormat.dwRGBAlphaBitMask = alpha;
	if (levels) {
		about.dwFlags |= DDSD_MIPMAPCOUNT;
		about.dwMipMapCount = levels;
	}
	IDirectDrawSurface7 *made = NULL;
	const HRESULT status = IDirectDraw7_CreateSurface(draw, &about, &made, NULL);
	if (FAILED(status))
		note(" surface %x", (int)status);
	return made;
}

static void paint(IDirectDrawSurface7 *on, DWORD color)
{
	DDBLTFX effects = {.dwSize = sizeof effects, .dwFillColor = color};
	IDirectDrawSurface7_Blt(on, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &effects);
}

/* ---- the object and its devices ---- */

static HRESULT CALLBACK seen_device(LPSTR about, LPSTR name, LPD3DDEVICEDESC7 caps, LPVOID context)
{
	note(" [%s %d]", name, IsEqualGUID(&caps->deviceGUID, &IID_IDirect3DRGBDevice));
	return D3DENUMRET_OK;
}
static HRESULT CALLBACK seen_old_device(GUID *id, LPSTR about, LPSTR name, D3DDEVICEDESC *card, D3DDEVICEDESC *other, LPVOID context)
{
	if (IsEqualGUID(id, &IID_IDirect3DRGBDevice))
		note(" [%s size %d %d flags %x %x model %d]", name, (int)card->dwSize, (int)other->dwSize, (int)card->dwFlags, (int)other->dwFlags, (int)other->dcmColorModel);
	return D3DENUMRET_OK;
}
static HRESULT CALLBACK seen_depth(DDPIXELFORMAT *format, void *context)
{
	note(" [%x %d %x]", (int)format->dwFlags, (int)format->dwZBufferBitDepth, (int)format->dwZBitMask);
	return D3DENUMRET_OK;
}
static HRESULT CALLBACK seen_texture(DDPIXELFORMAT *format, void *context)
{
	note(" [%x %d %x %x]", (int)format->dwFlags, (int)format->dwRGBBitCount, (int)format->dwRBitMask, (int)format->dwRGBAlphaBitMask);
	return D3DENUMRET_OK;
}
