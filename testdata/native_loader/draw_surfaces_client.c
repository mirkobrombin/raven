/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * DirectDraw's objects, surfaces, copies, palettes and clippers in memory, line by line as Windows' own library answers. */
#define COBJMACROS
#include <windows.h>
#include <ddraw.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "draw_surfaces_answers.inc"
#endif

static HWND window;
static IDirectDraw7 *seven;
static IDirectDraw *one;

static int left(void *face) { return face ? (int)IUnknown_Release((IUnknown *)face) : -1; }
static int held(void *face)
{
	IUnknown_AddRef((IUnknown *)face);
	return left(face);
}

/* ---- objects ---- */

static BOOL WINAPI seen(GUID *id, LPSTR description, LPSTR name, LPVOID context)
{
	note(" [%d %s %s]", id != NULL, description, name);
	++*(int *)context;
	return TRUE;
}
static BOOL WINAPI seen_wide(GUID *id, LPWSTR description, LPWSTR name, LPVOID context)
{
	note(" [%d %S %S]", id != NULL, description, name);
	++*(int *)context;
	return FALSE;
}
static BOOL WINAPI seen_monitor(GUID *id, LPSTR description, LPSTR name, LPVOID context, HMONITOR monitor)
{
	note(" [%d %s %s %d]", id != NULL, description, name, monitor != NULL);
	++*(int *)context;
	return FALSE;
}

static void objects(void)
{
	/* The import libraries leave this one out. */
	static const GUID third = {0x618f8ad4, 0x8b7a, 0x11d0, {0x8f, 0xcc, 0, 0xc0, 0x4f, 0xd9, 0x18, 0x9d}};
	static const struct { const char *name; const IID *iid; } faces[] = {{"unknown", &IID_IUnknown}, {"one", &IID_IDirectDraw}, {"two", &IID_IDirectDraw2}, {"three", &third},
		{"four", &IID_IDirectDraw4}, {"seven", &IID_IDirectDraw7}, {"surface", &IID_IDirectDrawSurface}, {"gamma", &IID_IDirectDrawGammaControl}};
	static const GUID odd = {0x12345678, 1, 2, {3, 4, 5, 6, 7, 8, 9, 10}};
	int count = 0;
	void *made = NULL;
	note("enumerate %x", (int)DirectDrawEnumerateA(seen, &count));
	note(" %d\n", count);
	note("enumerate wide %x", (int)DirectDrawEnumerateW(seen_wide, &count));
	note(" %d\n", count);
	note("enumerate more %x", (int)DirectDrawEnumerateExA(seen_monitor, &count, DDENUM_ATTACHEDSECONDARYDEVICES | DDENUM_DETACHEDSECONDARYDEVICES | DDENUM_NONDISPLAYDEVICES));
	note(" %d\n", count);
	note("enumerate nothing %x", (int)DirectDrawEnumerateA(NULL, NULL));
	note(" %x", (int)DirectDrawEnumerateExA(seen_monitor, &count, 0x100));
	note("\n");
	note("create %x\n", (int)DirectDrawCreate(NULL, &one, NULL));
	for (int face = 0; face < (int)ARRAYSIZE(faces); ++face) {
		void *other = NULL;
		const HRESULT status = IDirectDraw_QueryInterface(one, faces[face].iid, &other);
		note("face %s %x same %d", faces[face].name, (int)status, other == one);
		if (other) {
			note(" held %d", held(other));
			note(" first %d", held(one));
			note(" left %d", left(other));
		}
		note("\n");
	}
	note("create odd %x\n", (int)DirectDrawCreate((GUID *)&odd, (IDirectDraw **)&made, NULL));
	note("create more %x\n", (int)DirectDrawCreateEx(NULL, &made, &IID_IDirectDraw4, NULL));
	note("create more %x\n", (int)DirectDrawCreateEx(NULL, (void **)&seven, &IID_IDirectDraw7, NULL));
	note("create inside %x\n", (int)DirectDrawCreateEx(NULL, &made, &IID_IDirectDraw7, (IUnknown *)one));
	note("create nowhere %x\n", (int)DirectDrawCreate(NULL, NULL, NULL));
	IDirectDraw *software = NULL;
	note("create software %x", (int)DirectDrawCreate((GUID *)DDCREATE_EMULATIONONLY, &software, NULL));
	note(" %d\n", left(software));
	note("initialize %x\n", (int)IDirectDraw7_Initialize(seven, NULL));
	DDCAPS card = {.dwSize = sizeof card}, helper = {.dwSize = sizeof helper};
	note("caps %x\n", (int)IDirectDraw7_GetCaps(seven, &card, &helper));
	note("caps nothing %x\n", (int)IDirectDraw7_GetCaps(seven, NULL, NULL));
	note("helper caps %x two %x key %x fx %x palette %x stereo %x rops %x %x\n", (int)helper.dwCaps, (int)helper.dwCaps2, (int)helper.dwCKeyCaps, (int)helper.dwFXCaps, (int)helper.dwPalCaps, (int)helper.dwSVCaps,
		(int)helper.dwRops[0], (int)helper.dwRops[6]);
	note("helper surfaces %x old %x align %d %d stretch %d %d depth %x\n", (int)helper.ddsCaps.dwCaps, (int)helper.ddsOldCaps.dwCaps, (int)helper.dwAlignBoundarySrc, (int)helper.dwAlignSizeDest,
		(int)helper.dwMinOverlayStretch, (int)helper.dwMaxOverlayStretch, (int)helper.dwZBufferBitDepths);
	card.dwSize = 12;
	note("caps short %x\n", (int)IDirectDraw7_GetCaps(seven, &card, NULL));
}

/* ---- how programs share the screen ---- */

static void levels(void)
{
	static const DWORD tried[] = {0, DDSCL_NORMAL, DDSCL_EXCLUSIVE, DDSCL_FULLSCREEN, DDSCL_FULLSCREEN | DDSCL_NORMAL, DDSCL_NORMAL | DDSCL_MULTITHREADED, DDSCL_NORMAL | DDSCL_FPUPRESERVE, DDSCL_ALLOWMODEX,
		DDSCL_SETFOCUSWINDOW, DDSCL_CREATEDEVICEWINDOW, DDSCL_NORMAL | DDSCL_ALLOWREBOOT, DDSCL_NORMAL | 0x80000000, DDSCL_EXCLUSIVE | DDSCL_NORMAL};
	DDSURFACEDESC2 about = {.dwSize = sizeof about, .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT, .dwWidth = 8, .dwHeight = 8, .ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN};
	IDirectDrawSurface7 *surface = NULL;
	IDirectDrawPalette *palette = NULL;
	IDirectDrawClipper *clipper = NULL;
	PALETTEENTRY entries[256] = {{0}};
	note("surface too early %x\n", (int)IDirectDraw7_CreateSurface(seven, &about, &surface, NULL));
	note("palette too early %x\n", (int)IDirectDraw7_CreatePalette(seven, DDPCAPS_8BIT, entries, &palette, NULL));
	note("clipper early %x", (int)IDirectDraw7_CreateClipper(seven, 0, &clipper, NULL));
	note(" %d\n", left(clipper));
	note("cooperative %x", (int)IDirectDraw7_TestCooperativeLevel(seven));
	note(" mode early %x", (int)IDirectDraw7_SetDisplayMode(seven, 641, 480, 32, 0, 0));
	note("\n");
	for (int at = 0; at < (int)ARRAYSIZE(tried); ++at)
		{
			note("level %x", (int)tried[at]);
			note(" window %x", (int)IDirectDraw7_SetCooperativeLevel(seven, window, tried[at]));
			note(" without %x", (int)IDirectDraw7_SetCooperativeLevel(seven, NULL, tried[at]));
			note("\n");
		}
	note("level odd window %x\n", (int)IDirectDraw7_SetCooperativeLevel(seven, (HWND)(ULONG_PTR)0x1234, DDSCL_NORMAL));
	note("level %x", (int)IDirectDraw7_SetCooperativeLevel(seven, window, DDSCL_NORMAL));
	note(" %x", (int)IDirectDraw_SetCooperativeLevel(one, window, DDSCL_NORMAL));
	note("\n");
	note("cooperative %x", (int)IDirectDraw7_TestCooperativeLevel(seven));
	note(" restore %x", (int)IDirectDraw7_RestoreAllSurfaces(seven));
	note(" gdi %x", (int)IDirectDraw7_FlipToGDISurface(seven));
	note("\n");
	DDSURFACEDESC2 screen = {.dwSize = sizeof screen};
	note("mode %x", (int)IDirectDraw7_GetDisplayMode(seven, &screen));
	note(" flags %x", (int)screen.dwFlags);
	note("\n");
	screen.dwSize = 4;
	note("mode short %x\n", (int)IDirectDraw7_GetDisplayMode(seven, &screen));
}

/* ---- surfaces ---- */

static const DDPIXELFORMAT eight = {sizeof(DDPIXELFORMAT), DDPF_RGB | DDPF_PALETTEINDEXED8, 0, {8}, {0}, {0}, {0}, {0}},
	five = {sizeof(DDPIXELFORMAT), DDPF_RGB, 0, {16}, {0xf800}, {0x7e0}, {0x1f}, {0}}, fifteen = {sizeof(DDPIXELFORMAT), DDPF_RGB, 0, {16}, {0x7c00}, {0x3e0}, {0x1f}, {0}},
	solid = {sizeof(DDPIXELFORMAT), DDPF_RGB, 0, {32}, {0xff0000}, {0xff00}, {0xff}, {0}}, glass = {sizeof(DDPIXELFORMAT), DDPF_RGB | DDPF_ALPHAPIXELS, 0, {32}, {0xff0000}, {0xff00}, {0xff}, {0xff000000}},
	packed = {sizeof(DDPIXELFORMAT), DDPF_RGB, 0, {24}, {0xff0000}, {0xff00}, {0xff}, {0}}, squeezed = {sizeof(DDPIXELFORMAT), DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '1'), {0}, {0}, {0}, {0}, {0}},
	video = {sizeof(DDPIXELFORMAT), DDPF_FOURCC, MAKEFOURCC('Y', 'U', 'Y', '2'), {0}, {0}, {0}, {0}, {0}}, deep = {sizeof(DDPIXELFORMAT), DDPF_ZBUFFER, 0, {16}, {0}, {0xffff}, {0}, {0}},
	odd_format = {sizeof(DDPIXELFORMAT), DDPF_RGB, 0, {16}, {0xf00}, {0xf0}, {0xf}, {0}};

static void say_format(const DDPIXELFORMAT *format)
{
	note(" format %d %x %x bits %d %x %x %x %x", (int)format->dwSize, (int)format->dwFlags, (int)format->dwFourCC, (int)format->dwRGBBitCount, (int)format->dwRBitMask, (int)format->dwGBitMask, (int)format->dwBBitMask,
		(int)format->dwRGBAlphaBitMask);
}

static void say_surface(const char *name, IDirectDrawSurface7 *surface, HRESULT status, BOOL format)
{
	note("%s %x", name, (int)status);
	if (surface) {
		DDSURFACEDESC2 about = {.dwSize = sizeof about};
		note(" desc %x", (int)IDirectDrawSurface7_GetSurfaceDesc(surface, &about));
		note(" flags %x size %d %d pitch %d caps %x %x %x levels %d", (int)about.dwFlags, (int)about.dwWidth, (int)about.dwHeight, (int)about.lPitch, (int)about.ddsCaps.dwCaps, (int)about.ddsCaps.dwCaps2,
			(int)about.ddsCaps.dwCaps3, (int)about.dwMipMapCount);
		if (format)
			say_format(&about.ddpfPixelFormat);
	}
	note("\n");
}

static IDirectDrawSurface7 *memory(int width, int height, const DDPIXELFORMAT *format, DWORD more)
{
	DDSURFACEDESC2 about = {.dwSize = sizeof about, .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | (format ? DDSD_PIXELFORMAT : 0), .dwWidth = width, .dwHeight = height,
		.ddsCaps.dwCaps = (more ? more : DDSCAPS_OFFSCREENPLAIN) | DDSCAPS_SYSTEMMEMORY};
	IDirectDrawSurface7 *made = NULL;
	if (format)
		about.ddpfPixelFormat = *format;
	IDirectDraw7_CreateSurface(seven, &about, &made, NULL);
	return made;
}

static void surfaces(void)
{
	static const struct { const char *name; DWORD flags, caps, caps2; int width, height; const DDPIXELFORMAT *format; int levels; } tried[] = {
		{"plain", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 16, 9, &solid, 0},
		{"glass", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 16, 9, &glass, 0},
		{"palette", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 13, 9, &eight, 0},
		{"five", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 13, 9, &five, 0},
		{"fifteen", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 13, 9, &fifteen, 0},
		{"packed", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 13, 9, &packed, 0},
		{"odd format", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 13, 9, &odd_format, 0},
		{"squeezed", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, &squeezed, 0},
		{"video", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, &video, 0},
		{"depth", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_ZBUFFER | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, &deep, 0},
		{"depth unnamed", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_ZBUFFER | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, NULL, 0},
		{"target", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, &solid, 0},
		{"no caps", DDSD_WIDTH | DDSD_HEIGHT, 0, 0, 16, 8, &solid, 0},
		{"no width", DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, &solid, 0},
		{"empty", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 0, 8, &solid, 0},
		{"flat", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0, 8, 0, &solid, 0},
		{"texture", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, &solid, 0},
		{"managed", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_TEXTURE, DDSCAPS2_TEXTUREMANAGE, 16, 8, &five, 0},
		{"managed in memory", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY, DDSCAPS2_TEXTUREMANAGE, 16, 8, &five, 0},
		{"levels", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, &five, 0},
		{"three levels", DDSD_WIDTH | DDSD_HEIGHT | DDSD_MIPMAPCOUNT, DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, &five, 3},
		{"levels alone", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, &five, 0},
		{"levels without texture", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_MIPMAP | DDSCAPS_COMPLEX | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, &five, 0},
		{"primary sized", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_PRIMARYSURFACE, 0, 16, 8, NULL, 0},
		{"chain without exclusive", DDSD_BACKBUFFERCOUNT, DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX, 0, 0, 0, NULL, 0},
		{"back alone", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_BACKBUFFER | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, NULL, 0},
		{"front alone", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_FRONTBUFFER | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, NULL, 0},
		{"both memories", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY | DDSCAPS_VIDEOMEMORY, 0, 16, 8, NULL, 0},
		{"overlay", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_OVERLAY | DDSCAPS_SYSTEMMEMORY, 0, 16, 8, NULL, 0},
		{"cube", DDSD_WIDTH | DDSD_HEIGHT, DDSCAPS_TEXTURE | DDSCAPS_COMPLEX | DDSCAPS_SYSTEMMEMORY, DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALLFACES, 16, 16, &five, 0}};
	for (int at = 0; at < (int)ARRAYSIZE(tried); ++at) {
		DDSURFACEDESC2 about = {.dwSize = sizeof about, .dwFlags = DDSD_CAPS | tried[at].flags | (tried[at].format ? DDSD_PIXELFORMAT : 0), .dwWidth = tried[at].width, .dwHeight = tried[at].height,
			.ddsCaps = {.dwCaps = tried[at].caps, .dwCaps2 = tried[at].caps2}};
		IDirectDrawSurface7 *made = NULL;
		if (tried[at].format)
			about.ddpfPixelFormat = *tried[at].format;
		if (tried[at].flags & DDSD_MIPMAPCOUNT)
			about.dwMipMapCount = tried[at].levels;
		if (tried[at].flags & DDSD_BACKBUFFERCOUNT)
			about.dwBackBufferCount = 1;
		const HRESULT status = IDirectDraw7_CreateSurface(seven, &about, &made, NULL);
		say_surface(tried[at].name, made, status, TRUE);
		/* The levels below live as long as the surface they were made with. */
		for (IDirectDrawSurface7 *now = made, *next; now; now = next) {
			DDSCAPS2 below = {.dwCaps = DDSCAPS_TEXTURE};
			next = NULL;
			note("  below %x", (int)IDirectDrawSurface7_GetAttachedSurface(now, &below, &next));
			if (next)
				{
				note(" held %d", held(next));
				note(" left %d", left(next));
			}
			note("\n");
		}
		note("  left %d\n", left(made));
	}
	DDSURFACEDESC2 about = {.dwSize = sizeof about, .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT, .dwWidth = 4, .dwHeight = 4, .ddpfPixelFormat = solid,
		.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY};
	IDirectDrawSurface7 *made = NULL;
	about.dwSize = sizeof(DDSURFACEDESC);
	note("old description %x\n", (int)IDirectDraw7_CreateSurface(seven, &about, &made, NULL));
	about.dwSize = sizeof about;
	note("no place %x", (int)IDirectDraw7_CreateSurface(seven, &about, NULL, NULL));
	note(" inside %x", (int)IDirectDraw7_CreateSurface(seven, &about, &made, (IUnknown *)seven));
	note(" nothing %x\n", (int)IDirectDraw7_CreateSurface(seven, NULL, &made, NULL));
	/* Pixels of the program itself. */
	static DWORD own[6 * 6];
	about.dwFlags |= DDSD_LPSURFACE | DDSD_PITCH;
	about.lpSurface = own;
	about.lPitch = 24;
	HRESULT status = IDirectDraw7_CreateSurface(seven, &about, &made, NULL);
	say_surface("own pixels", made, status, FALSE);
	if (made) {
		DDBLTFX fill = {.dwSize = sizeof fill, .dwFillColor = 0x123456};
		note("own fill %x", (int)IDirectDrawSurface7_Blt(made, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fill));
		note(" %x %x %x\n", (int)own[0], (int)own[4], (int)own[6]);
		about.dwFlags = DDSD_LPSURFACE;
		about.lpSurface = own + 6;
		note("own moved %x", (int)IDirectDrawSurface7_SetSurfaceDesc(made, &about, 0));
		fill.dwFillColor = 0x654321;
		note(" fill %x", (int)IDirectDrawSurface7_Blt(made, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fill));
		note(" %x", (int)own[0]);
		note(" %x", (int)own[6]);
		note(" left %d", left(made));
		note("\n");
	}
}

/* ---- faces of a surface ---- */
