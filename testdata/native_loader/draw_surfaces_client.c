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

static HRESULT WINAPI counted(IDirectDrawSurface7 *surface, DDSURFACEDESC2 *about, void *context)
{
	note(" [%d %x]", (int)about->dwWidth, (int)about->ddsCaps.dwCaps);
	++*(int *)context;
	IDirectDrawSurface7_Release(surface);
	return DDENUMRET_OK;
}

static void surface_faces(void)
{
	static const struct { const char *name; const IID *iid; } faces[] = {{"unknown", &IID_IUnknown}, {"one", &IID_IDirectDrawSurface}, {"two", &IID_IDirectDrawSurface2}, {"three", &IID_IDirectDrawSurface3},
		{"four", &IID_IDirectDrawSurface4}, {"seven", &IID_IDirectDrawSurface7}, {"gamma", &IID_IDirectDrawGammaControl}, {"color", &IID_IDirectDrawColorControl}, {"draw", &IID_IDirectDraw7}};
	static const GUID tag = {0x11223344, 5, 6, {7, 8, 9, 10, 11, 12, 13, 14}};
	IDirectDrawSurface7 *surface = memory(16, 9, &solid, 0), *back = NULL, *copy = NULL;
	IUnknown *owner = NULL;
	DWORD value = 0, size;
	char data[8] = "";
	int count = 0;
	for (int face = 0; face < (int)ARRAYSIZE(faces); ++face) {
		void *other = NULL;
		note("surface face %s", faces[face].name);
		note(" %x", (int)IDirectDrawSurface7_QueryInterface(surface, faces[face].iid, &other));
		note(" same %d", other == surface);
		if (other)
			{
				note(" held %d", held(other));
				note(" first %d", held(surface));
				note(" left %d", left(other));
			}
		note("\n");
	}
	IDirectDrawSurface *old = NULL;
	IDirectDrawSurface7_QueryInterface(surface, &IID_IDirectDrawSurface, (void **)&old);
	DDSURFACEDESC small = {.dwSize = sizeof small};
	note("old desc %x", (int)IDirectDrawSurface_GetSurfaceDesc(old, &small));
	note(" flags %x", (int)small.dwFlags);
	note(" caps %x", (int)small.ddsCaps.dwCaps);
	note("\n");
	small.dwSize = sizeof(DDSURFACEDESC2);
	note("old desc long %x\n", (int)IDirectDrawSurface_GetSurfaceDesc(old, &small));
	IDirectDrawSurface_Release(old);
	note("owner %x", (int)IDirectDrawSurface7_GetDDInterface(surface, (void **)&owner));
	note(" same %d", owner == (IUnknown *)seven);
	note(" left %d", left(owner));
	note("\n");
	note("lost %x", (int)IDirectDrawSurface7_IsLost(surface));
	note(" restore %x", (int)IDirectDrawSurface7_Restore(surface));
	note(" flip %x", (int)IDirectDrawSurface7_Flip(surface, NULL, DDFLIP_WAIT));
	note("\n");
	note("status %x", (int)IDirectDrawSurface7_GetBltStatus(surface, DDGBS_CANBLT));
	note(" %x", (int)IDirectDrawSurface7_GetFlipStatus(surface, DDGFS_CANFLIP));
	note(" %x", (int)IDirectDrawSurface7_GetBltStatus(surface, 0));
	note("\n");
	note("overlay %x", (int)IDirectDrawSurface7_SetOverlayPosition(surface, 0, 0));
	note(" %x", (int)IDirectDrawSurface7_UpdateOverlayDisplay(surface, 0));
	note(" %x", (int)IDirectDrawSurface7_AddOverlayDirtyRect(surface, NULL));
	note("\n");
	note("batch %x", (int)IDirectDrawSurface7_BltBatch(surface, NULL, 0, 0));
	note(" lock pages %x", (int)IDirectDrawSurface7_PageLock(surface, 0));
	note(" %x", (int)IDirectDrawSurface7_PageUnlock(surface, 0));
	note("\n");
	note("unique %x", (int)IDirectDrawSurface7_GetUniquenessValue(surface, &value));
	const DWORD before = value;
	note(" change %x", (int)IDirectDrawSurface7_ChangeUniquenessValue(surface));
	IDirectDrawSurface7_GetUniquenessValue(surface, &value);
	note(" moved %d\n", (int)(value - before));
	size = 0;
	note("data missing %x", (int)IDirectDrawSurface7_GetPrivateData(surface, &tag, data, &size));
	note(" set %x", (int)IDirectDrawSurface7_SetPrivateData(surface, &tag, "raven", 6, 0));
	note(" small %x", (int)IDirectDrawSurface7_GetPrivateData(surface, &tag, data, &size));
	note(" size %d", (int)size);
	size = 8;
	note(" get %x", (int)IDirectDrawSurface7_GetPrivateData(surface, &tag, data, &size));
	note(" size %d", (int)size);
	note(" %s", data);
	note(" free %x", (int)IDirectDrawSurface7_FreePrivateData(surface, &tag));
	note(" again %x", (int)IDirectDrawSurface7_FreePrivateData(surface, &tag));
	note("\n");
	note("face data %x", (int)IDirectDrawSurface7_SetPrivateData(surface, &tag, window ? (void *)one : NULL, sizeof(void *), DDSPD_IUNKNOWNPOINTER));
	note(" held %d", held(one));
	IDirectDrawSurface7_FreePrivateData(surface, &tag);
	note(" then %d\n", held(one));
	note("volatile data %x", (int)IDirectDrawSurface7_SetPrivateData(surface, &tag, "raven", 6, DDSPD_VOLATILE));
	IDirectDrawSurface7_ChangeUniquenessValue(surface);
	size = 8;
	note(" get %x\n", (int)IDirectDrawSurface7_GetPrivateData(surface, &tag, data, &size));
	DDSURFACEDESC2 managed = {.dwSize = sizeof managed, .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT, .dwWidth = 16, .dwHeight = 16, .ddpfPixelFormat = five,
		.ddsCaps = {.dwCaps = DDSCAPS_TEXTURE, .dwCaps2 = DDSCAPS2_TEXTUREMANAGE}};
	IDirectDrawSurface7 *texture = NULL;
	IDirectDraw7_CreateSurface(seven, &managed, &texture, NULL);
	if (texture) {
		note("priority %x", (int)IDirectDrawSurface7_SetPriority(texture, 3));
		note(" %x", (int)IDirectDrawSurface7_GetPriority(texture, &value));
		note(" %d", (int)value);
		note(" detail %x", (int)IDirectDrawSurface7_SetLOD(texture, 1));
		note(" %x", (int)IDirectDrawSurface7_GetLOD(texture, &value));
		note(" %d\n", (int)value);
		left(texture);
	}
	/* What hangs on a surface. */
	back = memory(16, 9, &deep, DDSCAPS_ZBUFFER);
	note("attach depth %x", (int)IDirectDrawSurface7_AddAttachedSurface(surface, back));
	if (back) {
		note(" held %d", held(back));
		note(" again %x", (int)IDirectDrawSurface7_AddAttachedSurface(surface, back));
		DDSCAPS2 wanted = {.dwCaps = DDSCAPS_ZBUFFER};
		IDirectDrawSurface7 *found = NULL;
		note(" find %x", (int)IDirectDrawSurface7_GetAttachedSurface(surface, &wanted, &found));
		note(" same %d", found == back);
		if (found)
			left(found);
		wanted.dwCaps = DDSCAPS_BACKBUFFER;
		note(" find back %x", (int)IDirectDrawSurface7_GetAttachedSurface(surface, &wanted, &found));
		note(" all %x", (int)IDirectDrawSurface7_EnumAttachedSurfaces(surface, &count, counted));
		note(" delete %x", (int)IDirectDrawSurface7_DeleteAttachedSurface(surface, 0, back));
		note(" again %x", (int)IDirectDrawSurface7_DeleteAttachedSurface(surface, 0, back));
		note(" left %d\n", left(back));
	}
	back = memory(16, 9, &solid, 0);
	note("attach plain %x", (int)IDirectDrawSurface7_AddAttachedSurface(surface, back));
	note(" left %d", left(back));
	note("\n");
	back = memory(8, 9, &deep, DDSCAPS_ZBUFFER);
	note("attach small depth %x\n", (int)IDirectDrawSurface7_AddAttachedSurface(surface, back));
	left(back);
	note("duplicate %x", (int)IDirectDraw7_DuplicateSurface(seven, surface, &copy));
	if (copy) {
		DDBLTFX fill = {.dwSize = sizeof fill, .dwFillColor = 0x112233};
		DDSURFACEDESC2 about = {.dwSize = sizeof about};
		IDirectDrawSurface7_Blt(copy, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fill);
		if (!IDirectDrawSurface7_Lock(surface, NULL, &about, DDLOCK_WAIT, NULL))
			note(" shared %x", (int)*(DWORD *)about.lpSurface);
		IDirectDrawSurface7_Unlock(surface, NULL);
		note(" left %d", left(copy));
	}
	note("\n");
	count = 0;
	note("all surfaces %x", (int)IDirectDraw7_EnumSurfaces(seven, DDENUMSURFACES_ALL | DDENUMSURFACES_DOESEXIST, NULL, &count, counted));
	note(" %d\n", count);
	note("surfaces without rule %x\n", (int)IDirectDraw7_EnumSurfaces(seven, 0, NULL, &count, counted));
	note("left %d\n", left(surface));
}

/* ---- pixels ---- */

static DWORD sum_of(IDirectDrawSurface7 *surface)
{
	DDSURFACEDESC2 about = {.dwSize = sizeof about};
	DWORD sum = 2166136261U;
	const HRESULT status = IDirectDrawSurface7_Lock(surface, NULL, &about, DDLOCK_WAIT | DDLOCK_READONLY, NULL);
	if (status)
		return status;
	const int bytes = (int)about.ddpfPixelFormat.dwRGBBitCount / 8, unused = about.ddpfPixelFormat.dwRGBBitCount == 32 && !about.ddpfPixelFormat.dwRGBAlphaBitMask;
	for (DWORD y = 0; y < about.dwHeight; ++y)
		for (DWORD x = 0; x < about.dwWidth * bytes; ++x)
			sum = (sum ^ (unused && x % 4 == 3 ? 0 : ((BYTE *)about.lpSurface)[y * about.lPitch + x])) * 16777619U;
	IDirectDrawSurface7_Unlock(surface, NULL);
	return sum;
}

static void paint(IDirectDrawSurface7 *surface, DWORD seed)
{
	DDSURFACEDESC2 about = {.dwSize = sizeof about};
	if (IDirectDrawSurface7_Lock(surface, NULL, &about, DDLOCK_WAIT, NULL))
		return;
	const int bytes = (int)about.ddpfPixelFormat.dwRGBBitCount / 8;
	for (DWORD y = 0; y < about.dwHeight; ++y)
		for (DWORD x = 0; x < about.dwWidth; ++x) {
			/* A quarter of the picture has the key's colour. */
			const DWORD value = (x / 2 + y / 2) % 4 == 1 ? 0x10101 * 0x10 : (seed = seed * 69069 + 1) >> 7 & 0xffffff;
			memcpy((BYTE *)about.lpSurface + y * about.lPitch + x * bytes, &value, bytes);
		}
	IDirectDrawSurface7_Unlock(surface, NULL);
}

static void locks(void)
{
	IDirectDrawSurface7 *surface = memory(16, 9, &solid, 0);
	DDSURFACEDESC2 about = {.dwSize = sizeof about}, second = {.dwSize = sizeof second};
	RECT part = {2, 1, 7, 5}, outside = {2, 1, 17, 5}, empty = {4, 4, 4, 4}, inside = {8, 6, 10, 8};
	HDC dc = NULL, again = NULL;
	note("lock %x", (int)IDirectDrawSurface7_Lock(surface, NULL, &about, DDLOCK_WAIT, NULL));
	note(" flags %x", (int)about.dwFlags);
	note(" second %x", (int)IDirectDrawSurface7_Lock(surface, NULL, &second, 0, NULL));
	note(" dc %x", (int)IDirectDrawSurface7_GetDC(surface, &dc));
	note(" release %x", (int)IDirectDrawSurface7_ReleaseDC(surface, dc));
	note(" fill %x", (int)IDirectDrawSurface7_Blt(surface, NULL, NULL, NULL, DDBLT_COLORFILL, &(DDBLTFX){.dwSize = sizeof(DDBLTFX)}));
	note(" unlock %x", (int)IDirectDrawSurface7_Unlock(surface, NULL));
	note(" again %x", (int)IDirectDrawSurface7_Unlock(surface, NULL));
	note("\n");
	const BYTE *const whole = about.lpSurface;
	note("part %x", (int)IDirectDrawSurface7_Lock(surface, &part, &about, DDLOCK_WAIT, NULL));
	note(" at %d size %d %d", (int)((BYTE *)about.lpSurface - whole - about.lPitch), (int)about.dwWidth, (int)about.dwHeight);
	note(" other part %x", (int)IDirectDrawSurface7_Lock(surface, &inside, &second, DDLOCK_WAIT, NULL));
	note(" unlock whole %x", (int)IDirectDrawSurface7_Unlock(surface, NULL));
	note(" unlock %x", (int)IDirectDrawSurface7_Unlock(surface, &part));
	note(" other %x", (int)IDirectDrawSurface7_Unlock(surface, &inside));
	note("\n");
	while (!IDirectDrawSurface7_Unlock(surface, NULL)) {}
	note("outside %x", (int)IDirectDrawSurface7_Lock(surface, &outside, &about, DDLOCK_WAIT, NULL));
	note(" empty %x", (int)IDirectDrawSurface7_Lock(surface, &empty, &about, DDLOCK_WAIT, NULL));
	about.dwSize = 12;
	note(" short %x", (int)IDirectDrawSurface7_Lock(surface, NULL, &about, DDLOCK_WAIT, NULL));
	note(" nothing %x", (int)IDirectDrawSurface7_Lock(surface, NULL, NULL, DDLOCK_WAIT, NULL));
	note("\n");
	about.dwSize = sizeof about;
	note("dc %x", (int)IDirectDrawSurface7_GetDC(surface, &dc));
	note(" again %x", (int)IDirectDrawSurface7_GetDC(surface, &again));
	note(" lock %x", (int)IDirectDrawSurface7_Lock(surface, NULL, &about, 0, NULL));
	note(" unlock %x", (int)IDirectDrawSurface7_Unlock(surface, NULL));
	IDirectDrawSurface7 *of_dc = NULL;
	note(" owner %x", (int)IDirectDraw7_GetSurfaceFromDC(seven, dc, &of_dc));
	note(" same %d", of_dc == surface);
	if (of_dc)
		left(of_dc);
	SetPixel(dc, 3, 2, RGB(0x12, 0x34, 0x56));
	note(" other dc %x", (int)IDirectDrawSurface7_ReleaseDC(surface, (HDC)window));
	note(" release %x", (int)IDirectDrawSurface7_ReleaseDC(surface, dc));
	note(" again %x", (int)IDirectDrawSurface7_ReleaseDC(surface, dc));
	if (!IDirectDrawSurface7_Lock(surface, NULL, &about, DDLOCK_WAIT, NULL))
		note(" pixel %x", (int)(((DWORD *)((BYTE *)about.lpSurface + 2 * about.lPitch))[3] & 0xffffff));
	IDirectDrawSurface7_Unlock(surface, NULL);
	note("\n");
	left(surface);
	surface = memory(16, 9, &deep, DDSCAPS_ZBUFFER);
	note("dc of depth %x\n", surface ? (int)IDirectDrawSurface7_GetDC(surface, &dc) : -1);
	left(surface);
}

static void copies(const char *name, const DDPIXELFORMAT *format)
{
	static const struct { const char *name; int to[4], from[4]; DWORD flags, effects; } tried[] = {{"whole", {0}, {0}, 0, 0}, {"part", {1, 2, 9, 8}, {3, 1, 11, 7}, 0, 0}, {"grow", {0, 0, 16, 12}, {2, 2, 7, 6}, 0, 0},
		{"shrink", {2, 1, 9, 6}, {0, 0, 16, 12}, 0, 0}, {"key", {0}, {0}, DDBLT_KEYSRC, 0}, {"key grown", {0, 0, 16, 12}, {2, 2, 7, 6}, DDBLT_KEYSRC, 0}, {"own key", {0}, {0}, DDBLT_KEYSRCOVERRIDE, 0},
		{"target key", {0}, {0}, DDBLT_KEYDESTOVERRIDE, 0}, {"mirror", {0}, {0}, DDBLT_DDFX, DDBLTFX_MIRRORLEFTRIGHT}, {"flip", {0}, {0}, DDBLT_DDFX, DDBLTFX_MIRRORUPDOWN},
		{"mirror part", {1, 2, 9, 8}, {3, 1, 11, 7}, DDBLT_DDFX, DDBLTFX_MIRRORLEFTRIGHT}, {"turn", {0, 0, 12, 12}, {0, 0, 12, 12}, DDBLT_DDFX, DDBLTFX_ROTATE90}, {"beyond", {8, 8, 20, 20}, {0, 0, 12, 12}, 0, 0},
		{"from beyond", {0, 0, 12, 12}, {8, 8, 20, 20}, 0, 0}, {"backwards", {8, 8, 2, 2}, {0, 0, 6, 6}, 0, 0}, {"nothing", {4, 4, 4, 8}, {0, 0, 6, 6}, 0, 0}, {"no wait", {0}, {0}, DDBLT_ASYNC, 0},
		{"odd flag", {0}, {0}, 0x80000000, 0}};
	IDirectDrawSurface7 *to = memory(16, 12, format, 0), *from = memory(16, 12, format, 0);
	note("%s copies\n", name);
	if (!to || !from)
		return;
	const DDCOLORKEY key = {0x101010 & (format->dwRGBBitCount == 32 ? ~0U : (1U << format->dwRGBBitCount) - 1), 0x101010 & (format->dwRGBBitCount == 32 ? ~0U : (1U << format->dwRGBBitCount) - 1)};
	DDCOLORKEY got = {0};
	note("no key %x", (int)IDirectDrawSurface7_Blt(to, NULL, from, NULL, DDBLT_KEYSRC | DDBLT_WAIT, NULL));
	note(" get %x", (int)IDirectDrawSurface7_GetColorKey(from, DDCKEY_SRCBLT, &got));
	note("\n");
	note("set key %x", (int)IDirectDrawSurface7_SetColorKey(from, DDCKEY_SRCBLT, (DDCOLORKEY *)&key));
	note(" get %x", (int)IDirectDrawSurface7_GetColorKey(from, DDCKEY_SRCBLT, &got));
	note(" %x", (int)got.dwColorSpaceLowValue);
	note(" %x", (int)got.dwColorSpaceHighValue);
	note(" other %x", (int)IDirectDrawSurface7_GetColorKey(from, DDCKEY_DESTBLT, &got));
	note("\n");
	for (int at = 0; at < (int)ARRAYSIZE(tried); ++at) {
		DDBLTFX effects = {.dwSize = sizeof effects, .dwDDFX = tried[at].effects, .ddckSrcColorkey = key, .ddckDestColorkey = key};
		paint(to, 7);
		paint(from, 91);
		const HRESULT status = IDirectDrawSurface7_Blt(to, tried[at].to[2] ? (RECT *)tried[at].to : NULL, from, tried[at].from[2] ? (RECT *)tried[at].from : NULL, tried[at].flags | (tried[at].flags & DDBLT_ASYNC ? 0 : DDBLT_WAIT), &effects);
		note("%s", tried[at].name);
		note(" %x", (int)status);
		note(" %x", (int)sum_of(to));
		note("\n");
	}
	static const DWORD operations[] = {BLACKNESS, WHITENESS, SRCCOPY, SRCPAINT, PATCOPY, DSTINVERT};
	for (int at = 0; at < (int)ARRAYSIZE(operations); ++at) {
		DDBLTFX effects = {.dwSize = sizeof effects, .dwROP = operations[at]};
		paint(to, 7);
		const HRESULT status = IDirectDrawSurface7_Blt(to, NULL, from, NULL, DDBLT_ROP | DDBLT_WAIT, &effects);
		note("operation %x", (int)operations[at]);
		note(" %x", (int)status);
		note(" %x", (int)sum_of(to));
		note("\n");
	}
	static const struct { int x, y, from[4]; DWORD flags; } fast[] = {{0, 0, {0}, DDBLTFAST_NOCOLORKEY}, {3, 2, {1, 1, 8, 7}, DDBLTFAST_WAIT}, {3, 2, {1, 1, 8, 7}, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT}, {12, 2, {1, 1, 8, 7}, DDBLTFAST_WAIT},
		{0, 0, {4, 4, 20, 20}, DDBLTFAST_WAIT}, {-1, 0, {0, 0, 4, 4}, DDBLTFAST_WAIT}, {0, 0, {0, 0, 4, 4}, DDBLTFAST_DESTCOLORKEY | DDBLTFAST_WAIT}};
	for (int at = 0; at < (int)ARRAYSIZE(fast); ++at) {
		paint(to, 7);
		const HRESULT status = IDirectDrawSurface7_BltFast(to, fast[at].x, fast[at].y, from, fast[at].from[2] ? (RECT *)fast[at].from : NULL, fast[at].flags);
		note("fast %d", at);
		note(" %x", (int)status);
		note(" %x", (int)sum_of(to));
		note("\n");
	}
	/* A surface over itself, both ways. */
	RECT upper = {0, 0, 12, 9}, lower = {3, 2, 15, 11};
	paint(to, 7);
	note("down %x", (int)IDirectDrawSurface7_Blt(to, &lower, to, &upper, DDBLT_WAIT, NULL));
	note(" %x", (int)sum_of(to));
	paint(to, 7);
	note(" up %x", (int)IDirectDrawSurface7_Blt(to, &upper, to, &lower, DDBLT_WAIT, NULL));
	note(" %x\n", (int)sum_of(to));
	DDBLTFX fill = {.dwSize = sizeof fill, .dwFillColor = 0x89abcdef};
	RECT part = {3, 2, 9, 11}, beyond = {3, 2, 17, 11};
	note("fill %x", (int)IDirectDrawSurface7_Blt(to, &part, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fill));
	note(" %x", (int)sum_of(to));
	note(" beyond %x", (int)IDirectDrawSurface7_Blt(to, &beyond, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fill));
	note(" without colour %x", (int)IDirectDrawSurface7_Blt(to, &part, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, NULL));
	note("\n");
	note("depth fill %x", (int)IDirectDrawSurface7_Blt(to, &part, NULL, NULL, DDBLT_DEPTHFILL | DDBLT_WAIT, &fill));
	note(" nothing %x", (int)IDirectDrawSurface7_Blt(to, NULL, NULL, NULL, DDBLT_WAIT, NULL));
	note("\n");
	left(to);
	left(from);
}

static void between(void)
{
	static const struct { const char *name; const DDPIXELFORMAT *format; } formats[] = {{"eight", &eight}, {"five", &five}, {"fifteen", &fifteen}, {"packed", &packed}, {"solid", &solid}, {"glass", &glass}};
	for (int a = 0; a < (int)ARRAYSIZE(formats); ++a)
		for (int b = 0; b < (int)ARRAYSIZE(formats); ++b)
			if (a != b) {
				IDirectDrawSurface7 *to = memory(16, 12, formats[b].format, 0), *from = memory(16, 12, formats[a].format, 0);
				paint(to, 7);
				paint(from, 91);
				note("%s", formats[a].name);
				note(" to %s", formats[b].name);
				note(" %x", (int)IDirectDrawSurface7_Blt(to, NULL, from, NULL, DDBLT_WAIT, NULL));
				note(" %x", (int)sum_of(to));
				note(" fast %x", (int)IDirectDrawSurface7_BltFast(to, 0, 0, from, NULL, DDBLTFAST_WAIT));
				note("\n");
				left(to);
				left(from);
			}
}

/* ---- palettes and clippers ---- */

static void palettes(void)
{
	PALETTEENTRY entries[256], got[256];
	IDirectDrawPalette *palette = NULL, *found = NULL;
	IDirectDrawSurface7 *surface = memory(16, 12, &eight, 0), *direct = memory(4, 4, &solid, 0);
	DWORD caps = 0;
	HDC dc;
	for (int at = 0; at < 256; ++at)
		entries[at] = (PALETTEENTRY){(BYTE)(at * 3), (BYTE)(255 - at), (BYTE)(at * 7), (BYTE)(at & 1 ? 0 : 4)};
	static const DWORD kinds[] = {DDPCAPS_8BIT, DDPCAPS_8BIT | DDPCAPS_ALLOW256, DDPCAPS_4BIT, DDPCAPS_1BIT, DDPCAPS_2BIT, DDPCAPS_8BIT | DDPCAPS_INITIALIZE, DDPCAPS_8BIT | DDPCAPS_ALPHA, 0, DDPCAPS_4BIT | DDPCAPS_8BITENTRIES,
		DDPCAPS_8BIT | DDPCAPS_4BIT, DDPCAPS_8BIT | DDPCAPS_PRIMARYSURFACE};
	for (int at = 0; at < (int)ARRAYSIZE(kinds); ++at) {
		palette = NULL;
		note("palette %x", (int)kinds[at]);
		note(" %x", (int)IDirectDraw7_CreatePalette(seven, kinds[at], entries, &palette, NULL));
		if (palette) {
			note(" caps %x", (int)IDirectDrawPalette_GetCaps(palette, &caps));
			note(" %x", (int)caps);
			memset(got, 0xee, sizeof got);
			note(" get %x", (int)IDirectDrawPalette_GetEntries(palette, 0, 0, 2, got));
			note(" %x", (int)*(DWORD *)got);
			note(" %x", (int)*(DWORD *)(got + 1));
			note(" beyond %x", (int)IDirectDrawPalette_GetEntries(palette, 0, 255, 2, got));
			note(" left %d", left(palette));
		}
		note("\n");
	}
	IDirectDraw7_CreatePalette(seven, DDPCAPS_8BIT, entries, &palette, NULL);
	note("no palette %x", (int)IDirectDrawSurface7_GetPalette(surface, &found));
	note(" set %x", (int)IDirectDrawSurface7_SetPalette(surface, palette));
	note(" on colours %x", (int)IDirectDrawSurface7_SetPalette(direct, palette));
	note(" held %d", held(palette));
	note(" get %x", (int)IDirectDrawSurface7_GetPalette(surface, &found));
	note(" same %d", found == palette);
	note("\n");
	if (found)
		left(found);
	DDBLTFX fill = {.dwSize = sizeof fill, .dwFillColor = 77};
	IDirectDrawSurface7_Blt(surface, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fill);
	if (!IDirectDrawSurface7_GetDC(surface, &dc)) {
		RGBQUAD table[256];
		note("through the palette %x", (int)GetPixel(dc, 1, 1));
		note(" table %d", (int)GetDIBColorTable(dc, 0, 256, table));
		SetPixel(dc, 2, 2, RGB(entries[200].peRed, entries[200].peGreen, entries[200].peBlue));
		IDirectDrawSurface7_ReleaseDC(surface, dc);
		note(" %x\n", (int)sum_of(surface));
	}
	entries[77] = (PALETTEENTRY){1, 2, 3, 0};
	note("change %x", (int)IDirectDrawPalette_SetEntries(palette, 0, 77, 1, entries + 77));
	note(" beyond %x", (int)IDirectDrawPalette_SetEntries(palette, 0, 200, 100, entries));
	if (!IDirectDrawSurface7_GetDC(surface, &dc)) {
		note(" now %x", (int)GetPixel(dc, 1, 1));
		IDirectDrawSurface7_ReleaseDC(surface, dc);
	}
	note(" remove %x", (int)IDirectDrawSurface7_SetPalette(surface, NULL));
	note(" left %d", left(palette));
	note("\n");
	left(surface);
	left(direct);
}

static void clippers(void)
{
	struct { RGNDATAHEADER header; RECT parts[3]; } list = {{sizeof(RGNDATAHEADER), RDH_RECTANGLES, 2, 32, {2, 1, 12, 10}}, {{2, 1, 6, 5}, {8, 4, 12, 10}}}, got;
	IDirectDrawClipper *clipper = NULL, *found = NULL;
	IDirectDrawSurface7 *to = memory(16, 12, &solid, 0), *from = memory(16, 12, &solid, 0);
	RECT part = {3, 2, 11, 9}, source = {0, 0, 16, 12}, beyond = {-4, -3, 12, 9};
	HWND owner = NULL;
	DWORD size = 0;
	BOOL changed = 7;
	note("clipper %x", (int)DirectDrawCreateClipper(0, &clipper, NULL));
	note(" flags %x\n", (int)DirectDrawCreateClipper(1, &found, NULL));
	note("no list %x", (int)IDirectDrawClipper_GetClipList(clipper, NULL, NULL, &size));
	note(" window %x", (int)IDirectDrawClipper_GetHWnd(clipper, &owner));
	note(" %d", owner != NULL);
	note("\n");
	note("without clipper %x", (int)IDirectDrawSurface7_GetClipper(to, &found));
	note(" set %x", (int)IDirectDrawSurface7_SetClipper(to, clipper));
	note(" held %d", held(clipper));
	note("\n");
	paint(to, 7);
	paint(from, 91);
	note("empty clipper %x", (int)IDirectDrawSurface7_Blt(to, NULL, from, NULL, DDBLT_WAIT, NULL));
	note(" %x", (int)sum_of(to));
	note("\n");
	note("list %x", (int)IDirectDrawClipper_SetClipList(clipper, (RGNDATA *)&list, 0));
	note(" size %x", (int)IDirectDrawClipper_GetClipList(clipper, NULL, NULL, &size));
	note(" %d", (int)size);
	size = 40;
	note(" short %x", (int)IDirectDrawClipper_GetClipList(clipper, NULL, (RGNDATA *)&got, &size));
	note(" %d", (int)size);
	size = sizeof got;
	note(" part %x", (int)IDirectDrawClipper_GetClipList(clipper, &part, (RGNDATA *)&got, &size));
	note(" %d [%d %d %d %d] bound %d %d %d %d\n", (int)got.header.nCount, (int)got.parts[0].left, (int)got.parts[0].top, (int)got.parts[0].right, (int)got.parts[0].bottom, (int)got.header.rcBound.left, (int)got.header.rcBound.top,
		(int)got.header.rcBound.right, (int)got.header.rcBound.bottom);
	paint(to, 7);
	note("clipped %x", (int)IDirectDrawSurface7_Blt(to, NULL, from, NULL, DDBLT_WAIT, NULL));
	note(" %x", (int)sum_of(to));
	paint(to, 7);
	note(" grown %x", (int)IDirectDrawSurface7_Blt(to, NULL, from, &part, DDBLT_WAIT, NULL));
	note(" %x", (int)sum_of(to));
	paint(to, 7);
	note(" beyond %x", (int)IDirectDrawSurface7_Blt(to, &beyond, from, &source, DDBLT_WAIT, NULL));
	note(" %x", (int)sum_of(to));
	note(" fast %x", (int)IDirectDrawSurface7_BltFast(to, 0, 0, from, NULL, DDBLTFAST_WAIT));
	note("\n");
	DDBLTFX fill = {.dwSize = sizeof fill, .dwFillColor = 0x445566};
	note("clipped fill %x", (int)IDirectDrawSurface7_Blt(to, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fill));
	note(" %x\n", (int)sum_of(to));
	note("changed %x", (int)IDirectDrawClipper_IsClipListChanged(clipper, &changed));
	note(" %d", changed);
	note(" window %x", (int)IDirectDrawClipper_SetHWnd(clipper, 0, window));
	note(" list %x", (int)IDirectDrawClipper_SetClipList(clipper, (RGNDATA *)&list, 0));
	note(" get %x", (int)IDirectDrawClipper_GetHWnd(clipper, &owner));
	note(" same %d", owner == window);
	note(" none %x", (int)IDirectDrawClipper_SetHWnd(clipper, 0, NULL));
	note(" flags %x", (int)IDirectDrawClipper_SetHWnd(clipper, 1, window));
	note("\n");
	note("initialize %x", (int)IDirectDrawClipper_Initialize(clipper, NULL, 0));
	note(" remove %x", (int)IDirectDrawSurface7_SetClipper(to, NULL));
	note(" again %x", (int)IDirectDrawSurface7_SetClipper(to, NULL));
	note(" left %d", left(clipper));
	note("\n");
	left(to);
	left(from);
}

static void colors(void)
{
	copies("solid", &solid);
	copies("five", &five);
	copies("eight", &eight);
	copies("packed", &packed);
}

static DWORD WINAPI run_part(void *part)
{
	((void (*)(void))part)();
	return 0;
}

#ifdef SHOW_LINES
static LONG WINAPI crashed(EXCEPTION_POINTERS *about)
{
	note(" CRASH %x\n", (int)about->ExceptionRecord->ExceptionCode);
	ExitThread(1);
}
#endif

int raven_entry(void)
{
	static void (*const parts[])(void) = {objects, levels, surfaces, surface_faces, locks, colors, between, palettes, clippers};
#ifdef SHOW_LINES
	SetUnhandledExceptionFilter(crashed);
#endif
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	window = CreateWindowExA(0, "STATIC", "surfaces", WS_POPUP, 20, 20, 64, 48, NULL, NULL, NULL, NULL);
	for (int part = 0; part < (int)ARRAYSIZE(parts); ++part) {
#ifdef SHOW_LINES
		/* A call the library does not survive ends its part alone. */
		const HANDLE thread = CreateThread(NULL, 0, run_part, (void *)parts[part], 0, NULL);
		const DWORD start = GetTickCount();
		DWORD ended;
		MSG message;
		while ((ended = MsgWaitForMultipleObjects(1, &thread, FALSE, 1000, QS_ALLINPUT)) != WAIT_OBJECT_0 && GetTickCount() - start < 20000)
			while (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE))
				DispatchMessageA(&message);
		if (ended != WAIT_OBJECT_0)
			note("part %d hangs\n", part);
#else
		run_part((void *)parts[part]);
#endif
	}
	note("left %d", left(seven));
	note(" %d", left(one));
	note("\n");
	measured_end();
	return 0;
}
