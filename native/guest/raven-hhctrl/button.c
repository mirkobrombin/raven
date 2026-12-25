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

static void press(button *self)
{
	help_window *const owner = window_of(self);
	const WCHAR *const command = self->command ? self->command : L"";
	if (!StrCmpNIW(command, L"Related Topics", 14)) {
		show_pages(self, owner);
	} else if (!StrCmpNIW(command, L"ALink", 5) || !StrCmpNIW(command, L"KLink", 5)) {
		if (owner && owner->book && self->items[0]) {
			const WCHAR *const words = StrChrW(self->items[0], ';');
			HH_AKLINK link = {sizeof link};
			link.pszKeywords = words ? words + 1 : self->items[0];
			link.pszWindow = owner->type ? owner->type->wide.pszType : NULL;
			look_up(owner->handle, open_book(owner->book->path), *command == 'A' || *command == 'a' ? L"ALink Name" : NULL, &link);
		}
	} else if (!StrCmpNIW(command, L"Close", 5)) {
		if (owner)
			PostMessageW(owner->handle, WM_CLOSE, 0, 0);
	} else if (!StrCmpNIW(command, L"Minimize", 8) || !StrCmpNIW(command, L"Maximize", 8)) {
		if (owner)
			ShowWindow(owner->handle, command[1] == 'i' ? SW_MINIMIZE : IsZoomed(owner->handle) ? SW_RESTORE : SW_MAXIMIZE);
	} else if (!StrCmpNIW(command, L"HH Version", 10)) {
		MessageBoxW(owner ? owner->handle : NULL, L"HTML Help 4.74", L"HTML Help", MB_OK);
	} else if (!StrCmpNIW(command, L"Shortcut", 8) || !StrCmpNIW(command, L"WinHelp", 7)) {
		/* "window class,program,arguments;message,word,value": a window that is there is told, and otherwise the program is started. Books come
		 * from anywhere, so the user says whether a program starts. */
		const WCHAR *const item = self->items[0], *const parts = item ? StrChrW(item, ';') : NULL;
		WCHAR *const first = item ? copy_part(item, parts ? parts - item : lstrlenW(item)) : NULL;
		WCHAR *program = first ? StrChrW(first, ',') : NULL, *arguments;
		HWND there;
		/* Only for the pages of a help window: a page of the web has no such say. */
		if (!first || !owner) {
			release_memory(first);
			return;
		}
		if (program)
			*program++ = 0;
		arguments = program ? StrChrW(program, ',') : NULL;
		if (arguments)
			*arguments++ = 0;
		there = *first ? FindWindowW(first, NULL) : NULL;
		if (!there && program && *program) {
			WCHAR question[600];
			wnsprintfW(question, ARRAYSIZE(question), L"This help page wants to start a program:\n\n%s %s\n\nStart it?", program, arguments ? arguments : L"");
			if (MessageBoxW(owner->handle, question, L"HTML Help", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
				ShellExecuteW(owner->handle, L"open", program, arguments, NULL, SW_SHOWNORMAL);
		} else if (there) {
			SetForegroundWindow(there);
		}
		if (there && parts) {
			const WCHAR *const word = StrChrW(parts + 1, ','), *const value = word ? StrChrW(word + 1, ',') : NULL;
			const UINT message = StrToIntW(parts + 1);
			/* Only commands of a menu are passed on. */
			if (message == WM_COMMAND || message == WM_SYSCOMMAND)
				PostMessageW(there, message, word ? StrToIntW(word + 1) : 0, value ? StrToIntW(value + 1) : 0);
		}
		release_memory(first);
	}
}

/* ---- the button ---- */

static WNDPROC button_before;

static LRESULT CALLBACK holder_proc(HWND handle, UINT message, WPARAM word, LPARAM value)
{
	button *const self = (button *)GetWindowLongPtrW(handle, GWLP_USERDATA);
	if (message == WM_LBUTTONUP && self && GetCapture() == handle) {
		RECT box;
		const POINT at = {(short)LOWORD(value), (short)HIWORD(value)};
		CallWindowProcW(button_before, handle, message, word, value);
		GetClientRect(handle, &box);
		if (PtInRect(&box, at)) {
			InterlockedIncrement(&self->references);
			press(self);
			drop(self);
		}
		return 0;
	}
	if (message == WM_KEYUP && word == VK_SPACE && self)
		press(self);
	return CallWindowProcW(button_before, handle, message, word, value);
}

static HRESULT WINAPI object_SetClientSite(IOleObject *face, IOleClientSite *client)
{
	button *const self = OWN(face, object);
	if (client)
		IOleClientSite_AddRef(client);
	if (self->client)
		IOleClientSite_Release(self->client);
	self->client = client;
	return S_OK;
}
