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

static HRESULT WINAPI clipper_get_list(IDirectDrawClipper *face, RECT *within, RGNDATA *out, DWORD *size)
{
	clipper *const self = clipper_of(face);
	if (!size)
		return DDERR_INVALIDPARAMS;
	ENTER;
	RGNDATA *const list = clipper_list(self, within);
	if (!list)
		ANSWER(DDERR_NOCLIPLIST);
	const DWORD needed = sizeof list->rdh + list->rdh.nRgnSize, room = *size;
	*size = needed;
	if (out && room >= needed)
		memcpy(out, list, needed);
	release(list);
	ANSWER(out && room < needed ? DDERR_REGIONTOOSMALL : DD_OK);
}
static HRESULT WINAPI clipper_set_list(IDirectDrawClipper *face, RGNDATA *list, DWORD flags)
{
	clipper *const self = clipper_of(face);
	ENTER;
	if (self->window)
		ANSWER(DDERR_CLIPPERISUSINGHWND);
	RGNDATA *kept = NULL;
	if (list) {
		const DWORD size = sizeof(RGNDATAHEADER) + list->rdh.nCount * sizeof(RECT);
		if (list->rdh.dwSize != sizeof(RGNDATAHEADER) || list->rdh.iType != RDH_RECTANGLES)
			ANSWER(DDERR_INVALIDPARAMS);
		if (!(kept = grab(size)))
			ANSWER(DDERR_OUTOFMEMORY);
		memcpy(kept, list, size);
	}
	release(self->list);
	self->list = kept;
	self->changed = TRUE;
	ANSWER(DD_OK);
}
static HRESULT WINAPI clipper_get_window(IDirectDrawClipper *face, HWND *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = clipper_of(face)->window;
	return DD_OK;
}
static HRESULT WINAPI clipper_set_window(IDirectDrawClipper *face, DWORD flags, HWND window)
{
	if (flags)
		return DDERR_INVALIDPARAMS;
	clipper_of(face)->window = window;
	return DD_OK;
}
static HRESULT WINAPI clipper_initialize(IDirectDrawClipper *face, IDirectDraw *owner, DWORD flags) { return DDERR_ALREADYINITIALIZED; }
static HRESULT WINAPI clipper_changed(IDirectDrawClipper *face, WINBOOL *out)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = clipper_of(face)->changed;
	return DD_OK;
}

static IDirectDrawClipperVtbl clipper_table = {clipper_query, clipper_reference, clipper_release, clipper_get_list, clipper_get_window, clipper_initialize, clipper_changed,
	clipper_set_list, clipper_set_window};

HRESULT make_clipper(DWORD flags, IDirectDrawClipper **out)
{
	clipper *made;
	if (!out || flags)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (!(made = grab(sizeof *made)))
		return DDERR_OUTOFMEMORY;
	made->face.lpVtbl = &clipper_table;
	made->held = 1;
	*out = &made->face;
	return DD_OK;
}
