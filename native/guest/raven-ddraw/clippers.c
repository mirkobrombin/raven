/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Clippers: where a copy may draw, from a list of rectangles or from what shows of a window. */
#include "directdraw.h"

clipper *clipper_of(IDirectDrawClipper *face) { return (clipper *)face; }

static HRESULT WINAPI clipper_query(IDirectDrawClipper *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDirectDrawClipper) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IDirectDrawClipper_AddRef(face);
	return S_OK;
}
static ULONG WINAPI clipper_reference(IDirectDrawClipper *face) { return InterlockedIncrement(&clipper_of(face)->held); }
static ULONG WINAPI clipper_release(IDirectDrawClipper *face)
{
	clipper *const self = clipper_of(face);
	const LONG left = InterlockedDecrement(&self->held);
	if (!left) {
		release(self->list);
		release(self);
	}
	return left;
}

/* A window's client area, in the screen's coordinates: a window lies in a host window of its own, which nothing of this program covers. */
static void window_area(HWND window, RECT *out)
{
	POINT corner = {0, 0};
	if (!IsWindowVisible(window) || IsIconic(window) || !GetClientRect(window, out)) {
		SetRectEmpty(out);
		return;
	}
	ClientToScreen(window, &corner);
	OffsetRect(out, corner.x, corner.y);
}

RGNDATA *clipper_list(const clipper *from, const RECT *within)
{
	RECT area = {0};
	const DWORD count = from->list ? from->list->rdh.nCount : 1;
	if (!from->list && !from->window)
		return NULL;
	if (from->window)
		window_area(from->window, &area);
	const RECT *const parts = from->window ? &area : (const RECT *)from->list->Buffer;
	RGNDATA *const made = grab(sizeof made->rdh + count * sizeof(RECT));
	if (!made)
		return NULL;
	/* The bounds stay those of the whole list. */
	made->rdh = (RGNDATAHEADER){sizeof made->rdh, RDH_RECTANGLES, 0, 0, from->window ? area : from->list->rdh.rcBound};
	for (DWORD at = 0; at < (from->window ? 1 : count); ++at) {
		RECT part = parts[at];
		if (!IsRectEmpty(&part) && (!within || IntersectRect(&part, &parts[at], within)))
			((RECT *)made->Buffer)[made->rdh.nCount++] = part;
	}
	made->rdh.nRgnSize = made->rdh.nCount * sizeof(RECT);
	return made;
}
