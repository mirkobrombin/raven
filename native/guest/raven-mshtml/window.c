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

/* Puts a new part in the place of the old one and goes there. */
static HRESULT put_part(object *self, const WCHAR *part, VARIANT *value)
{
	static const WCHAR *const order[] = {L"protocol", L"host", L"pathname", L"search", L"hash"};
	const BSTR text = text_of(value);
	builder made = {0};
	int index;
	for (index = 0; index < ARRAYSIZE(order); ++index) {
		VARIANT old, port;
		const WCHAR *own;
		give_address_part(&old, address_of(self), order[index]);
		own = old.bstrVal;
		if (!lstrcmpW(part, order[index])) {
			own = text;
			if (*own && index == 3 && *own != '?')
				add_char(&made, '?');
			if (index == 4 && *own != '#')
				add_char(&made, '#');
			if (index == 2 && *own != '/')
				add_char(&made, '/');
			add_text(&made, own);
			if (!index && *own && own[lstrlenW(own) - 1] != ':')
				add_char(&made, ':');
		} else if (index == 1 && (!lstrcmpW(part, L"hostname") || !lstrcmpW(part, L"port"))) {
			give_address_part(&port, address_of(self), *part == 'p' ? L"hostname" : L"port");
			add_text(&made, *part == 'p' ? port.bstrVal : text);
			if (*(*part == 'p' ? text : port.bstrVal)) {
				add_char(&made, ':');
				add_text(&made, *part == 'p' ? text : port.bstrVal);
			}
			VariantClear(&port);
		} else {
			add_text(&made, own);
		}
		if (!index && StrStrW(address_of(self), L"://"))
			add_text(&made, L"//");
		VariantClear(&old);
	}
	navigate(view_of(self)->page, made.text, NULL);
	release_memory(made.text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT get_href(object *self, VARIANT *out) { return give_text(out, address_of(self)); }

static HRESULT put_href(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	navigate(view_of(self)->page, text, NULL);
	SysFreeString(text);
	return S_OK;
}

ADDRESS_PART(protocol)
ADDRESS_PART(host)
ADDRESS_PART(hostname)
ADDRESS_PART(port)
ADDRESS_PART(pathname)
ADDRESS_PART(search)
ADDRESS_PART(hash)

static HRESULT go_to(object *self, VARIANT *args, int count, VARIANT *out) { return count ? put_href(self, args) : E_INVALIDARG; }

static HRESULT load_again(object *self, VARIANT *args, int count, VARIANT *out)
{
	document *const page = view_of(self)->page;
	WCHAR *const address = copy_text(address_of(self));
	const HRESULT status = load_address(page, address ? address : L"about:blank", NULL);
	release_memory(address);
	return status;
}

static HRESULT address_text(object *self, VARIANT *args, int count, VARIANT *out) { return get_href(self, out); }

static const member location_members[] = {{L"href", get_href, put_href}, {L"protocol", get_protocol, put_protocol}, {L"host", get_host, put_host},
	{L"hostname", get_hostname, put_hostname}, {L"port", get_port, put_port}, {L"pathname", get_pathname, put_pathname},
	{L"search", get_search, put_search}, {L"hash", get_hash, put_hash}, {L"reload", .call = load_again}, {L"replace", .call = go_to},
	{L"assign", .call = go_to}, {L"toString", .call = address_text}, {0}};
static const face *const location_faces[] = {&face_IHTMLLocation, NULL};
static const member *const location_tables[] = {location_members, NULL};
static class_info location_class = {location_faces, location_tables, destroy_aspect};

HRESULT give_location(VARIANT *out, window *view) { return give_aspect(out, &location_class, view, 0); }

/* ---- the history, which is the program's ---- */

static IWebBrowser2 *browser_of(window *view)
{
	IWebBrowser2 *browser = NULL;
	document *page = view->page;
	while (page->outer)
		page = page->outer;
	return SUCCEEDED(site_service(page, &IID_IWebBrowserApp, &IID_IWebBrowser2, (void **)&browser)) ? browser : NULL;
}
