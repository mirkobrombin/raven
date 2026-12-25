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

static help_window *window_of(const button *self)
{
	HWND at = self->window;
	IOleInPlaceSite *place;
	/* A button no one sees still knows the window of its page. */
	if (!at && self->client && SUCCEEDED(IOleClientSite_QueryInterface(self->client, &IID_IOleInPlaceSite, (void **)&place))) {
		if (FAILED(IOleInPlaceSite_GetWindow(place, &at)))
			at = NULL;
		IOleInPlaceSite_Release(place);
	}
	at = at ? GetAncestor(at, GA_ROOT) : NULL;
	return at ? (help_window *)GetPropW(at, L"RavenHelp") : NULL;
}

static void show_pages(button *self, help_window *owner)
{
	WCHAR *pages = NULL, *titles = NULL;
	SIZE_T pages_size = 1, titles_size = 1;
	const WCHAR *chosen;
	int index, count = 0;
	for (index = 0; index < ARRAYSIZE(self->items); ++index)
		if (self->items[index]) {
			pages_size += lstrlenW(self->items[index]) + 2;
			titles_size += lstrlenW(self->items[index]) + 2;
		}
	pages = allocate(pages_size * sizeof *pages);
	titles = allocate(titles_size * sizeof *titles);
	if (pages && titles) {
		WCHAR *page = pages, *title = titles;
		for (index = 0; index < ARRAYSIZE(self->items); ++index) {
			const WCHAR *const item = self->items[index], *const parted = item ? StrChrW(item, ';') : NULL;
			if (!parted)
				continue;
			lstrcpynW(title, item, parted - item + 1);
			lstrcpynW(page, parted + 1, StrCSpnW(parted + 1, L";") + 1);
			title += lstrlenW(title) + 1;
			page += lstrlenW(page) + 1;
			++count;
		}
		chosen = !count ? NULL : count == 1 ? pages : choose_page(owner ? owner->handle : NULL, pages, titles);
		if (chosen && owner && owner->browser) {
			WCHAR *const whole = topic_address(owner->book, chosen);
			const BSTR address = SysAllocString(whole);
			IWebBrowser2_Navigate(owner->browser, address, NULL, NULL, NULL, NULL);
			SysFreeString(address);
			release_memory(whole);
		}
	}
	release_memory(pages);
	release_memory(titles);
}
