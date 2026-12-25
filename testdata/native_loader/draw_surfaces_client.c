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
