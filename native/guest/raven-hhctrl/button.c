/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: the control pages of help hold, a button for the pages that belong to the one shown, for a shortcut or for closing the
 * window; scripts press it with HHClick. */
#include "hhctrl.h"
#include <objsafe.h>
#include <shellapi.h>

enum { ID_CLICK = 1, ID_TEXT };

typedef struct {
	IOleObject object;
	IOleInPlaceObject place;
	IPersistPropertyBag bag;
	IDispatch names;
	IObjectSafety safety;
	LONG references;
	IOleClientSite *client;
	IOleInPlaceSite *held;
	HWND window;
	SIZEL extent;
	/* What the button does and what is written on it; the pages as "title;page" texts. */
	WCHAR *command, *text, *flags, *items[64];
} button;

#define OWN(face, part) CONTAINING_RECORD(face, button, part)

static HRESULT query(button *self, REFIID riid, void **out)
{
	*out = NULL;
	if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IOleObject))
		*out = &self->object;
	else if (IsEqualGUID(riid, &IID_IOleInPlaceObject) || IsEqualGUID(riid, &IID_IOleWindow))
		*out = &self->place;
	else if (IsEqualGUID(riid, &IID_IPersistPropertyBag) || IsEqualGUID(riid, &IID_IPersist))
		*out = &self->bag;
	else if (IsEqualGUID(riid, &IID_IDispatch))
		*out = &self->names;
	else if (IsEqualGUID(riid, &IID_IObjectSafety))
		*out = &self->safety;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static void leave_place(button *self)
{
	IOleInPlaceSite *const held = self->held;
	if (self->window) {
		SetWindowLongPtrW(self->window, GWLP_USERDATA, 0);
		DestroyWindow(self->window);
	}
	self->window = NULL;
	self->held = NULL;
	if (held) {
		IOleInPlaceSite_OnInPlaceDeactivate(held);
		IOleInPlaceSite_Release(held);
	}
}

static ULONG drop(button *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	int index;
	if (left)
		return left;
	self->references = 1;
	leave_place(self);
	if (self->client)
		IOleClientSite_Release(self->client);
	release_memory(self->command);
	release_memory(self->text);
	release_memory(self->flags);
	for (index = 0; index < ARRAYSIZE(self->items); ++index)
		release_memory(self->items[index]);
	release_memory(self);
	InterlockedDecrement(&objects);
	return 0;
}

#define UNKNOWN(type, part) \
	static HRESULT WINAPI part##_QueryInterface(type *face, REFIID riid, void **out) { return query(OWN(face, part), riid, out); } \
	static ULONG WINAPI part##_AddRef(type *face) { return InterlockedIncrement(&OWN(face, part)->references); } \
	static ULONG WINAPI part##_Release(type *face) { return drop(OWN(face, part)); }

UNKNOWN(IOleObject, object)
UNKNOWN(IOleInPlaceObject, place)
UNKNOWN(IPersistPropertyBag, bag)
UNKNOWN(IDispatch, names)
UNKNOWN(IObjectSafety, safety)

/* ---- what it does ---- */
