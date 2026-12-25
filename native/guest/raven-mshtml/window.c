/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: the window object of a page and what hangs from it: timers, the address, the history, the browser, the screen, the
 * clipboard and the storage. */
#include "page.h"

static window *of(object *self) { return (window *)self; }

/* An object that says something about its window. */
typedef struct {
	object base;
	window *view;
	int kind;
} aspect;

static window *view_of(object *self) { return ((aspect *)self)->view; }

static void destroy_aspect(object *self) { object_drop(&view_of(self)->base); }

static HRESULT give_aspect(VARIANT *out, class_info *kind, window *view, int which)
{
	aspect *const made = object_create(kind, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->view = view;
	made->kind = which;
	object_add(&view->base);
	return give_object(out, &made->base);
}

/* ---- the address ---- */

HRESULT give_address_part(VARIANT *out, const WCHAR *address, const WCHAR *part)
{
	const int whole = lstrlenW(address), hash = StrCSpnW(address, L"#"), query = StrCSpnW(address, L"?#");
	const int scheme = StrCSpnW(address, L":/?#");
	const BOOL named = address[scheme] == ':', deep = named && address[scheme + 1] == '/' && address[scheme + 2] == '/';
	const int host = scheme + 3, path = deep ? host + StrCSpnW(address + host, L"/?#") : named ? scheme + 1 : 0;
	WCHAR *made = NULL;
	HRESULT status;
	if (!lstrcmpW(part, L"href")) {
		made = copy_text(address);
	} else if (!lstrcmpW(part, L"protocol")) {
		made = copy_part(address, named ? scheme + 1 : 0);
	} else if (!lstrcmpW(part, L"hash")) {
		made = copy_part(address + hash, whole - hash);
	} else if (!lstrcmpW(part, L"search")) {
		made = copy_part(address + query, hash - query);
	} else if (!lstrcmpW(part, L"pathname")) {
		/* Without its first slash for a file of the machine, as programs know it. */
		made = copy_part(address + path, query - path);
	} else {
		const int length = deep ? path - host : 0;
		int colon = 0;
		while (colon < length && address[host + colon] != ':')
			++colon;
		if (!lstrcmpW(part, L"host"))
			made = copy_part(address + host, length);
		else if (!lstrcmpW(part, L"hostname"))
			made = copy_part(address + host, colon);
		else if (colon < length)
			made = copy_part(address + host + colon + 1, length - colon - 1);
		else
			made = copy_text(!StrCmpNIW(address, L"http:", 5) ? L"80" : !StrCmpNIW(address, L"https:", 6) ? L"443" : L"");
	}
	status = give_text(out, made ? made : L"");
	release_memory(made);
	return status;
}

static const WCHAR *address_of(object *self)
{
	const WCHAR *const address = view_of(self)->page->address;
	return address ? address : L"about:blank";
}

#define ADDRESS_PART(name) \
	static HRESULT get_##name(object *self, VARIANT *out) { return give_address_part(out, address_of(self), L"" #name); } \
	static HRESULT put_##name(object *self, VARIANT *value) { return put_part(self, L"" #name, value); }
