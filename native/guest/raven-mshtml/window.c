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

static HRESULT move_history(object *self, int steps)
{
	IWebBrowser2 *const browser = browser_of(view_of(self));
	if (!browser)
		return S_OK;
	for (; steps < 0; ++steps)
		IWebBrowser2_GoBack(browser);
	for (; steps > 0; --steps)
		IWebBrowser2_GoForward(browser);
	IWebBrowser2_Release(browser);
	return S_OK;
}

static HRESULT history_length(object *self, VARIANT *out) { return give_number(out, 0); }
static HRESULT history_back(object *self, VARIANT *args, int count, VARIANT *out) { return move_history(self, -1); }
static HRESULT history_forward(object *self, VARIANT *args, int count, VARIANT *out) { return move_history(self, 1); }

static HRESULT history_go(object *self, VARIANT *args, int count, VARIANT *out)
{
	const int steps = is_missing(args, count, 0) ? 0 : number_of(args, 0);
	return steps ? move_history(self, steps) : load_again(self, NULL, 0, out);
}

static const member history_members[] = {{L"length", history_length}, {L"back", .call = history_back}, {L"forward", .call = history_forward},
	{L"go", .call = history_go}, {0}};
static const face *const history_faces[] = {&face_IOmHistory, NULL};
static const member *const history_tables[] = {history_members, NULL};
static class_info history_class = {history_faces, history_tables, destroy_aspect};

/* ---- the browser ---- */

static HRESULT agent(VARIANT *out, BOOL whole)
{
	char text[512];
	WCHAR *made;
	DWORD size = sizeof text;
	HRESULT status;
	if (FAILED(ObtainUserAgentString(0, text, &size)))
		lstrcpyA(text, "Mozilla/4.0 (compatible; MSIE 8.0; Windows NT 6.1; Trident/4.0)");
	made = widen(text, -1, CP_ACP);
	/* The version is all that follows the first name. */
	status = give_text(out, made ? whole || !StrChrW(made, '/') ? made : StrChrW(made, '/') + 1 : L"");
	release_memory(made);
	return status;
}

static HRESULT language(VARIANT *out, LANGID id)
{
	WCHAR text[LOCALE_NAME_MAX_LENGTH] = L"en-us";
	GetLocaleInfoW(MAKELCID(id, SORT_DEFAULT), LOCALE_SNAME, text, ARRAYSIZE(text));
	CharLowerW(text);
	return give_text(out, text);
}

static HRESULT app_code(object *self, VARIANT *out) { return give_text(out, L"Mozilla"); }
static HRESULT app_name(object *self, VARIANT *out) { return give_text(out, L"Microsoft Internet Explorer"); }
static HRESULT app_version(object *self, VARIANT *out) { return agent(out, FALSE); }
static HRESULT user_agent(object *self, VARIANT *out) { return agent(out, TRUE); }
static HRESULT cookies_on(object *self, VARIANT *out) { return give_flag(out, TRUE); }
static HRESULT minor_version(object *self, VARIANT *out) { return give_text(out, L"0"); }
static HRESULT cpu_class(object *self, VARIANT *out) { return give_text(out, sizeof(void *) == 8 ? L"x64" : L"x86"); }
static HRESULT platform(object *self, VARIANT *out) { return give_text(out, sizeof(void *) == 8 ? L"Win64" : L"Win32"); }
static HRESULT system_language(object *self, VARIANT *out) { return language(out, GetSystemDefaultLangID()); }
static HRESULT browser_language(object *self, VARIANT *out) { return language(out, GetUserDefaultUILanguage()); }
static HRESULT user_language(object *self, VARIANT *out) { return language(out, GetUserDefaultLangID()); }
static HRESULT connection_speed(object *self, VARIANT *out) { return give_number(out, 0); }
static HRESULT java_on(object *self, VARIANT *args, int count, VARIANT *out) { return give_flag(out, FALSE); }

static HRESULT on_line(object *self, VARIANT *out)
{
	document *const page = view_of(self)->page;
	return give_flag(out, page != NULL);
}

static HRESULT list_length(object *self, VARIANT *out) { return give_number(out, 0); }
static HRESULT list_refresh(object *self, VARIANT *args, int count, VARIANT *out) { return S_OK; }

/* Plugins of other browsers: there are none. */
static const member list_members[] = {{L"length", list_length}, {L"refresh", .call = list_refresh}, {0}};
static const face *const plugins_faces[] = {&face_IHTMLPluginsCollection, NULL};
static const face *const kinds_faces[] = {&face_IHTMLMimeTypesCollection, NULL};
static const member *const list_tables[] = {list_members, NULL};
static class_info plugins_class = {plugins_faces, list_tables, destroy_aspect};
static class_info kinds_class = {kinds_faces, list_tables, destroy_aspect};

static HRESULT plugins(object *self, VARIANT *out) { return give_aspect(out, &plugins_class, view_of(self), 0); }
static HRESULT kinds(object *self, VARIANT *out) { return give_aspect(out, &kinds_class, view_of(self), 0); }
static HRESULT object_word(object *self, VARIANT *args, int count, VARIANT *out) { return give_text(out, L"[object]"); }

static const member navigator_members[] = {{L"appCodeName", app_code}, {L"appName", app_name}, {L"appVersion", app_version}, {L"userAgent", user_agent},
	{L"cookieEnabled", cookies_on}, {L"appMinorVersion", minor_version}, {L"cpuClass", cpu_class}, {L"platform", platform},
	{L"systemLanguage", system_language}, {L"browserLanguage", browser_language}, {L"userLanguage", user_language},
	{L"connectionSpeed", connection_speed}, {L"onLine", on_line}, {L"plugins", plugins}, {L"mimeTypes", kinds}, {L"javaEnabled", .call = java_on},
	{L"taintEnabled", .call = java_on}, {L"toString", .call = object_word}, {0}};
static const face *const navigator_faces[] = {&face_IOmNavigator, NULL};
static const member *const navigator_tables[] = {navigator_members, NULL};
static class_info navigator_class = {navigator_faces, navigator_tables, destroy_aspect};

/* ---- the screen ---- */

static HRESULT device(VARIANT *out, int which)
{
	const HDC dc = GetDC(NULL);
	const int value = GetDeviceCaps(dc, which);
	ReleaseDC(NULL, dc);
	return give_number(out, value);
}

static HRESULT work_area(VARIANT *out, BOOL wide)
{
	RECT area = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
	SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
	return give_number(out, wide ? area.right - area.left : area.bottom - area.top);
}

static HRESULT screen_width(object *self, VARIANT *out) { return give_number(out, GetSystemMetrics(SM_CXSCREEN)); }
static HRESULT screen_height(object *self, VARIANT *out) { return give_number(out, GetSystemMetrics(SM_CYSCREEN)); }
static HRESULT avail_width(object *self, VARIANT *out) { return work_area(out, TRUE); }
static HRESULT avail_height(object *self, VARIANT *out) { return work_area(out, FALSE); }
static HRESULT color_depth(object *self, VARIANT *out) { return device(out, BITSPIXEL); }
static HRESULT dots_x(object *self, VARIANT *out) { return device(out, LOGPIXELSX); }
static HRESULT dots_y(object *self, VARIANT *out) { return device(out, LOGPIXELSY); }
static HRESULT zero(object *self, VARIANT *out) { return give_number(out, 0); }
static HRESULT ignore(object *self, VARIANT *value) { return S_OK; }
static HRESULT smooth_fonts(object *self, VARIANT *out) { return give_flag(out, TRUE); }

static const member screen_members[] = {{L"width", screen_width}, {L"height", screen_height}, {L"availWidth", avail_width}, {L"availHeight", avail_height},
	{L"colorDepth", color_depth}, {L"pixelDepth", color_depth}, {L"bufferDepth", zero, ignore}, {L"updateInterval", zero, ignore},
	{L"fontSmoothingEnabled", smooth_fonts}, {L"logicalXDPI", dots_x}, {L"logicalYDPI", dots_y}, {L"deviceXDPI", dots_x}, {L"deviceYDPI", dots_y}, {0}};
static const face *const screen_faces[] = {&face_IHTMLScreen, &face_IHTMLScreen2, NULL};
static const member *const screen_tables[] = {screen_members, NULL};
static class_info screen_class = {screen_faces, screen_tables, destroy_aspect};

/* ---- the clipboard ---- */

static BOOL is_text_kind(const VARIANT *args, int count)
{
	const BSTR kind = count ? text_of(args) : NULL;
	const BOOL right = kind && !lstrcmpiW(kind, L"Text");
	SysFreeString(kind);
	return right;
}

static HRESULT set_clip(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR text = count > 1 ? text_of(args + 1) : NULL;
	const SIZE_T size = text ? (SysStringLen(text) + 1) * sizeof(WCHAR) : 0;
	const HGLOBAL kept = text && is_text_kind(args, count) ? GlobalAlloc(GMEM_MOVEABLE, size) : NULL;
	BOOL done = FALSE;
	if (kept) {
		CopyMemory(GlobalLock(kept), text, size);
		GlobalUnlock(kept);
		if (OpenClipboard(view_of(self)->page->window)) {
			EmptyClipboard();
			done = SetClipboardData(CF_UNICODETEXT, kept) != NULL;
			CloseClipboard();
		}
		if (!done)
			GlobalFree(kept);
	}
	SysFreeString(text);
	return give_flag(out, done);
}

static HRESULT get_clip(object *self, VARIANT *args, int count, VARIANT *out)
{
	HGLOBAL kept;
	HRESULT status = give_object(out, NULL);
	/* What the user copied is not for a page from elsewhere. */
	if (!is_text_kind(args, count) || !is_trusted(view_of(self)->page) || !OpenClipboard(view_of(self)->page->window))
		return status;
	if ((kept = GetClipboardData(CF_UNICODETEXT))) {
		const WCHAR *const text = GlobalLock(kept);
		if (text)
			status = give_text(out, text);
		GlobalUnlock(kept);
	}
	CloseClipboard();
	return status;
}

static HRESULT clear_clip(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BOOL opened = OpenClipboard(view_of(self)->page->window);
	if (opened) {
		EmptyClipboard();
		CloseClipboard();
	}
	return give_flag(out, opened);
}

static const member clip_members[] = {{L"setData", .call = set_clip}, {L"getData", .call = get_clip}, {L"clearData", .call = clear_clip}, {0}};
static const face *const clip_faces[] = {&face_IHTMLDataTransfer, NULL};
static const member *const clip_tables[] = {clip_members, NULL};
static class_info clip_class = {clip_faces, clip_tables, destroy_aspect};

/* ---- storage: what pages keep from one time to the next, by where they came from ---- */

static HKEY open_storage(object *self)
{
	const aspect *const own = (aspect *)self;
	WCHAR path[400];
	VARIANT host;
	WCHAR *at;
	HKEY key = NULL;
	give_address_part(&host, address_of(self), L"hostname");
	wnsprintfW(path, ARRAYSIZE(path), L"Software\\Microsoft\\Internet Explorer\\DOMStorage\\%s\\%s", own->kind ? L"Session" : L"Local",
		*host.bstrVal ? host.bstrVal : L"machine");
	for (at = path + lstrlenW(L"Software\\Microsoft\\Internet Explorer\\DOMStorage\\Session\\"); *at; ++at)
		if (*at == '/')
			*at = '_';
	VariantClear(&host);
	return RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, own->kind ? REG_OPTION_VOLATILE : 0, KEY_ALL_ACCESS, NULL, &key, NULL) ? NULL : key;
}

static HRESULT read_stored(object *self, const WCHAR *name, VARIANT *out)
{
	const HKEY key = open_storage(self);
	DWORD size = 0;
	WCHAR *text;
	HRESULT status = give_object(out, NULL);
	if (key && !RegGetValueW(key, NULL, name, RRF_RT_REG_SZ, NULL, NULL, &size) && (text = allocate(size + sizeof *text))) {
		if (!RegGetValueW(key, NULL, name, RRF_RT_REG_SZ, NULL, text, &size))
			status = give_text(out, text);
		release_memory(text);
	}
	if (key)
		RegCloseKey(key);
	return status;
}

static HRESULT store_text(object *self, const WCHAR *name, VARIANT *value)
{
	const HKEY key = open_storage(self);
	const BSTR text = text_of(value);
	LONG failed = ERROR_ACCESS_DENIED;
	if (key) {
		failed = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)text, (SysStringLen(text) + 1) * sizeof(WCHAR));
		RegCloseKey(key);
	}
	SysFreeString(text);
	return failed ? HRESULT_FROM_WIN32(failed) : S_OK;
}

static HRESULT stored_length(object *self, VARIANT *out)
{
	const HKEY key = open_storage(self);
	DWORD values = 0;
	if (key) {
		RegQueryInfoKeyW(key, NULL, NULL, NULL, NULL, NULL, NULL, &values, NULL, NULL, NULL, NULL);
		RegCloseKey(key);
	}
	return give_number(out, values);
}

static HRESULT stored_room(object *self, VARIANT *out) { return give_number(out, 5000000); }

static HRESULT stored_key(object *self, VARIANT *args, int count, VARIANT *out)
{
	const HKEY key = open_storage(self);
	WCHAR name[1024];
	DWORD length = ARRAYSIZE(name);
	const BOOL found = key && count && !RegEnumValueW(key, number_of(args, 0), name, &length, NULL, NULL, NULL, NULL);
	if (key)
		RegCloseKey(key);
	return found ? give_text(out, name) : give_object(out, NULL);
}

static HRESULT stored_item(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = count ? text_of(args) : NULL;
	const HRESULT status = read_stored(self, name, out);
	SysFreeString(name);
	return status;
}

static HRESULT store_item(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = count ? text_of(args) : NULL;
	const HRESULT status = count > 1 ? store_text(self, name, args + 1) : E_INVALIDARG;
	SysFreeString(name);
	return status;
}

static HRESULT remove_stored(object *self, VARIANT *args, int count, VARIANT *out)
{
	const HKEY key = open_storage(self);
	const BSTR name = count ? text_of(args) : NULL;
	if (key) {
		RegDeleteValueW(key, name);
		RegCloseKey(key);
	}
	SysFreeString(name);
	return S_OK;
}

static HRESULT clear_stored(object *self, VARIANT *args, int count, VARIANT *out)
{
	const HKEY key = open_storage(self);
	WCHAR name[1024];
	DWORD length = ARRAYSIZE(name);
	while (key && !RegEnumValueW(key, 0, name, &length, NULL, NULL, NULL, NULL) && !RegDeleteValueW(key, name))
		length = ARRAYSIZE(name);
	if (key)
		RegCloseKey(key);
	return S_OK;
}

static BOOL find_stored(object *self, const WCHAR *name, VARIANT *out)
{
	read_stored(self, name, out);
	return out->vt == VT_BSTR;
}

static const member storage_members[] = {{L"length", stored_length}, {L"remainingSpace", stored_room}, {L"key", .call = stored_key},
	{L"getItem", .call = stored_item}, {L"setItem", .call = store_item}, {L"removeItem", .call = remove_stored}, {L"clear", .call = clear_stored}, {0}};
static const face *const storage_faces[] = {&face_IHTMLStorage, NULL};
static const member *const storage_tables[] = {storage_members, NULL};
static class_info storage_class = {storage_faces, storage_tables, destroy_aspect, find_stored, store_text};

/* ---- what makes pictures, choices and requests ---- */

static HRESULT make_image(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const made = node_create(view_of(self)->page, NODE_ELEMENT, L"img");
	if (!made)
		return E_OUTOFMEMORY;
	if (!is_missing(args, count, 0))
		object_write_name(&made->base, L"width", args);
	if (!is_missing(args, count, 1))
		object_write_name(&made->base, L"height", args + 1);
	return give_object(out, &made->base);
}

static HRESULT make_option(object *self, VARIANT *args, int count, VARIANT *out)
{
	static const WCHAR *const names[] = {L"text", L"value", L"defaultSelected", L"selected"};
	node *const made = node_create(view_of(self)->page, NODE_ELEMENT, L"option");
	int index;
	if (!made)
		return E_OUTOFMEMORY;
	for (index = 0; index < ARRAYSIZE(names); ++index)
		if (!is_missing(args, count, index) && (index < 2 || flag_of(args + index)))
			object_write_name(&made->base, names[index], args + index);
	return give_object(out, &made->base);
}

static HRESULT make_request(object *self, VARIANT *args, int count, VARIANT *out)
{
	CLSID clsid;
	HRESULT status = CLSIDFromProgID(L"Microsoft.XMLHTTP", &clsid);
	if (SUCCEEDED(status) && SUCCEEDED(status = CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&out->pdispVal)))
		out->vt = VT_DISPATCH;
	return status;
}

static const member image_maker_members[] = {{L"create", .call = make_image}, {0}}, option_maker_members[] = {{L"create", .call = make_option}, {0}},
	request_maker_members[] = {{L"create", .call = make_request}, {0}};
static const face *const image_maker_faces[] = {&face_IHTMLImageElementFactory, NULL}, *const option_maker_faces[] = {&face_IHTMLOptionElementFactory, NULL},
	*const request_maker_faces[] = {&face_IHTMLXMLHttpRequestFactory, NULL};
static const member *const image_maker_tables[] = {image_maker_members, NULL}, *const option_maker_tables[] = {option_maker_members, NULL},
	*const request_maker_tables[] = {request_maker_members, NULL};
static class_info image_maker_class = {image_maker_faces, image_maker_tables, destroy_aspect};
static class_info option_maker_class = {option_maker_faces, option_maker_tables, destroy_aspect};
static class_info request_maker_class = {request_maker_faces, request_maker_tables, destroy_aspect};

/* ---- timers ---- */

struct timer {
	struct timer *next;
	UINT_PTR id;
	IDispatch *call;
	WCHAR *text, *language;
	BOOL repeats;
};

static void free_timer(struct timer *one)
{
	if (one->call)
		IDispatch_Release(one->call);
	release_memory(one->text);
	release_memory(one->language);
	release_memory(one);
}

static void stop_timer(window *view, UINT_PTR id)
{
	struct timer **at = &view->timers, *found;
	while (*at && (*at)->id != id)
		at = &(*at)->next;
	if (!(found = *at))
		return;
	*at = found->next;
	if (view->page->messages)
		KillTimer(view->page->messages, id);
	free_timer(found);
}

void close_timers(window *view)
{
	while (view->timers)
		stop_timer(view, view->timers->id);
}

void run_timer(window *view, UINT_PTR id)
{
	struct timer *one = view->timers;
	IDispatch *call;
	WCHAR *text, *tongue;
	VARIANT ignored;
	while (one && one->id != id)
		one = one->next;
	if (!one)
		return;
	/* A script that shows a dialog lets other timers run, but none within itself. */
	if ((call = one->call))
		IDispatch_AddRef(call);
	text = copy_text(one->text);
	tongue = copy_text(one->language);
	if (!one->repeats)
		stop_timer(view, id);
	VariantInit(&ignored);
	if (call) {
		call_function(call, object_dispatch(&view->base), NULL, 0, &ignored);
		IDispatch_Release(call);
	} else if (text) {
		run_script(view->page, tongue, text, 0);
	}
	VariantClear(&ignored);
	release_memory(text);
	release_memory(tongue);
}

static HRESULT start_timer(window *view, VARIANT *args, int count, BOOL repeats, VARIANT *out)
{
	struct timer *const made = count ? allocate(sizeof *made) : NULL;
	const int wait = count > 1 ? number_of(args + 1, 0) : 0;
	if (!made)
		return count ? E_OUTOFMEMORY : E_INVALIDARG;
	made->id = ++view->next_timer;
	made->repeats = repeats;
	if ((made->call = dispatch_of(args))) {
		IDispatch_AddRef(made->call);
	} else {
		const BSTR text = text_of(args), tongue = is_missing(args, count, 2) ? NULL : text_of(args + 2);
		made->text = copy_text(text);
		made->language = copy_text(tongue);
		SysFreeString(text);
		SysFreeString(tongue);
	}
	made->next = view->timers;
	view->timers = made;
	SetTimer(messages_of(view->page), made->id, wait > 0 ? wait : 1, NULL);
	return give_number(out, (LONG)made->id);
}

static HRESULT set_timeout(object *self, VARIANT *args, int count, VARIANT *out) { return start_timer(of(self), args, count, FALSE, out); }
static HRESULT set_interval(object *self, VARIANT *args, int count, VARIANT *out) { return start_timer(of(self), args, count, TRUE, out); }

static HRESULT clear_timer(object *self, VARIANT *args, int count, VARIANT *out)
{
	if (!is_missing(args, count, 0))
		stop_timer(of(self), number_of(args, 0));
	return S_OK;
}

/* ---- the window ---- */

static BOOL is_frame(const node *one) { return (is_tag(one, L"iframe") || is_tag(one, L"frame")) && one->content; }

static node *frame_at(document *page, int index)
{
	node *one;
	for (one = &page->base; one; one = node_after(one, &page->base))
		if (is_frame(one) && !index--)
			return one;
	return NULL;
}

static HRESULT frame_count(object *self, VARIANT *out)
{
	int count = 0;
	while (frame_at(of(self)->page, count))
		++count;
	return give_number(out, count);
}

static node *frame_named(document *page, const WCHAR *name)
{
	node *one;
	for (one = &page->base; one; one = node_after(one, &page->base)) {
		const WCHAR *const own = is_frame(one) ? attribute_of(one, L"name") : NULL, *const id = is_frame(one) ? attribute_of(one, L"id") : NULL;
		if ((own && !lstrcmpiW(own, name)) || (id && !lstrcmpiW(id, name)))
			return one;
	}
	return NULL;
}

static HRESULT frame_item(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *found;
	if (is_missing(args, count, 0))
		return E_INVALIDARG;
	found = args[0].vt == VT_BSTR ? frame_named(of(self)->page, args[0].bstrVal) : frame_at(of(self)->page, number_of(args, -1));
	return found ? give_shared(out, &found->content->view->base) : DISP_E_MEMBERNOTFOUND;
}

/* Names a page gives its frames and elements, and those its scripts define, are the window's too. */
static BOOL find_name(object *self, const WCHAR *name, VARIANT *out)
{
	document *const page = of(self)->page;
	node *found;
	if (*name >= '0' && *name <= '9')
		found = frame_at(page, StrToIntW(name));
	else
		found = frame_named(page, name);
	if (found)
		return SUCCEEDED(give_shared(out, &found->content->view->base));
	if (script_find(page, name, out))
		return TRUE;
	if ((found = find_by_id(page, name, FALSE)))
		return SUCCEEDED(give_node(out, found));
	/* A name goes to forms, pictures and objects, and to all that share it when there are more. */
	return (found = find_by_id(page, name, TRUE)) && SUCCEEDED(give_node(out, found));
}

static BOOL has_name(object *self, const WCHAR *name)
{
	document *const page = of(self)->page;
	return (*name >= '0' && *name <= '9' ? frame_at(page, StrToIntW(name)) : frame_named(page, name)) || script_has(page, name) || find_by_id(page, name, TRUE);
}

static HRESULT call_name(object *self, const WCHAR *name, WORD flags, VARIANT *args, int count, VARIANT *out)
{
	return script_call(of(self)->page, name, flags, args, count, out);
}

static HRESULT store_name(object *self, const WCHAR *name, VARIANT *value) { return script_store(of(self)->page, name, value); }

static HRESULT get_self(object *self, VARIANT *out) { return give_shared(out, self); }

static HRESULT get_parent(object *self, VARIANT *out)
{
	const document *const outer = of(self)->page->outer;
	return give_shared(out, outer ? &outer->view->base : self);
}

static HRESULT get_top(object *self, VARIANT *out)
{
	const document *page = of(self)->page;
	while (page->outer)
		page = page->outer;
	return give_shared(out, &page->view->base);
}

static HRESULT get_document(object *self, VARIANT *out)
{
	settle(of(self)->page);
	return give_shared(out, &of(self)->page->base.base);
}

static HRESULT get_location(object *self, VARIANT *out)
{
	window *const view = of(self);
	/* The same each time, so that what a script hangs on it stays. The window's own holds no reference on the window. */
	if (!view->location) {
		if (!(view->location = object_create(&location_class, sizeof(aspect))))
			return E_OUTOFMEMORY;
		((aspect *)view->location)->view = view;
	}
	return give_shared(out, view->location);
}

static HRESULT put_location(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	navigate(of(self)->page, text, NULL);
	SysFreeString(text);
	return S_OK;
}

static HRESULT get_history(object *self, VARIANT *out) { return give_aspect(out, &history_class, of(self), 0); }
static HRESULT get_navigator(object *self, VARIANT *out) { return give_aspect(out, &navigator_class, of(self), 0); }
static HRESULT get_screen(object *self, VARIANT *out) { return give_aspect(out, &screen_class, of(self), 0); }
static HRESULT get_clip_data(object *self, VARIANT *out) { return give_aspect(out, &clip_class, of(self), 0); }
static HRESULT get_local(object *self, VARIANT *out) { return give_aspect(out, &storage_class, of(self), 0); }
static HRESULT get_session(object *self, VARIANT *out) { return give_aspect(out, &storage_class, of(self), 1); }
static HRESULT get_image(object *self, VARIANT *out) { return give_aspect(out, &image_maker_class, of(self), 0); }
static HRESULT get_option(object *self, VARIANT *out) { return give_aspect(out, &option_maker_class, of(self), 0); }
static HRESULT get_request(object *self, VARIANT *out) { return give_aspect(out, &request_maker_class, of(self), 0); }
static HRESULT get_event(object *self, VARIANT *out) { return current_event(of(self), out); }
static HRESULT get_external(object *self, VARIANT *out) { return give_external(out, of(self)->page); }
static HRESULT get_closed(object *self, VARIANT *out) { return give_flag(out, of(self)->closed); }
static HRESULT get_nothing(object *self, VARIANT *out) { return give_object(out, NULL); }

static HRESULT get_name(object *self, VARIANT *out)
{
	const node *const frame = of(self)->page->frame;
	const WCHAR *const name = of(self)->name ? of(self)->name : frame ? attribute_of(frame, L"name") : NULL;
	return give_text(out, name ? name : L"");
}

static HRESULT put_name(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	release_memory(of(self)->name);
	of(self)->name = copy_text(text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT get_status(object *self, VARIANT *out) { return give_text(out, of(self)->status ? of(self)->status : L""); }

static HRESULT put_status(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	release_memory(of(self)->status);
	of(self)->status = copy_text(text);
	show_status(of(self)->page, text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT get_frame_element(object *self, VARIANT *out) { return give_node(out, of(self)->page->frame); }

static HRESULT corner(object *self, VARIANT *out, BOOL left)
{
	POINT at = {0, 0};
	if (of(self)->page->window)
		ClientToScreen(of(self)->page->window, &at);
	return give_number(out, left ? at.x : at.y);
}

static HRESULT get_screen_left(object *self, VARIANT *out) { return corner(self, out, TRUE); }
static HRESULT get_screen_top(object *self, VARIANT *out) { return corner(self, out, FALSE); }

static HRESULT inner(object *self, VARIANT *out, BOOL wide)
{
	SIZE size;
	view_size(of(self)->page, &size);
	return give_number(out, wide ? size.cx : size.cy);
}

static HRESULT get_inner_width(object *self, VARIANT *out) { return inner(self, out, TRUE); }
static HRESULT get_inner_height(object *self, VARIANT *out) { return inner(self, out, FALSE); }
static HRESULT get_page_x(object *self, VARIANT *out) { return give_number(out, of(self)->page->scroll_x); }
static HRESULT get_page_y(object *self, VARIANT *out) { return give_number(out, of(self)->page->scroll_y); }

static HRESULT get_arguments(object *self, VARIANT *out) { return VariantCopy(out, &of(self)->dialog_arguments); }
static HRESULT get_result(object *self, VARIANT *out) { return VariantCopy(out, &of(self)->result); }
static HRESULT put_result(object *self, VARIANT *value) { return VariantCopyInd(&of(self)->result, value); }

static HRESULT say(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR text = is_missing(args, count, 0) ? SysAllocString(L"") : text_of(args);
	show_message(of(self)->page, text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT ask(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR text = is_missing(args, count, 0) ? SysAllocString(L"") : text_of(args);
	const BOOL agreed = ask_question(of(self)->page, text);
	SysFreeString(text);
	return give_flag(out, agreed);
}

static HRESULT ask_words(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR text = is_missing(args, count, 0) ? SysAllocString(L"") : text_of(args);
	const BSTR otherwise = is_missing(args, count, 1) ? SysAllocString(L"undefined") : text_of(args + 1);
	out->bstrVal = ask_text(of(self)->page, text, otherwise);
	out->vt = out->bstrVal ? VT_BSTR : VT_NULL;
	SysFreeString(text);
	SysFreeString(otherwise);
	return S_OK;
}

static HRESULT open_dialog(object *self, VARIANT *args, int count, VARIANT *out, BOOL modal)
{
	document *const page = of(self)->page;
	const BSTR address = count ? text_of(args) : NULL, options = is_missing(args, count, 2) ? NULL : text_of(args + 2);
	WCHAR *const whole = address ? join_address(page, address) : NULL;
	window *made = NULL;
	HRESULT status = E_INVALIDARG;
	if (whole)
		status = show_dialog(page->window, whole, NULL, is_missing(args, count, 1) ? NULL : args + 1, options, modal ? out : NULL, modal, modal ? NULL : &made);
	if (SUCCEEDED(status) && !modal)
		status = give_object(out, made ? &made->base : NULL);
	release_memory(whole);
	SysFreeString(address);
	SysFreeString(options);
	return status;
}

static HRESULT modal_dialog(object *self, VARIANT *args, int count, VARIANT *out) { return open_dialog(self, args, count, out, TRUE); }
static HRESULT modeless_dialog(object *self, VARIANT *args, int count, VARIANT *out) { return open_dialog(self, args, count, out, FALSE); }

static HRESULT open_window(object *self, VARIANT *args, int count, VARIANT *out)
{
	document *const page = of(self)->page;
	const BSTR address = is_missing(args, count, 0) ? SysAllocString(L"") : text_of(args), name = is_missing(args, count, 1) ? NULL : text_of(args + 1);
	const document *top = page;
	node *frame = NULL;
	IWebBrowser2 *browser;
	HRESULT status = give_object(out, NULL);
	while (top->outer)
		top = top->outer;
	if (name && *name && *name != '_')
		frame = frame_named((document *)top, name);
	if (frame || (name && (!lstrcmpiW(name, L"_self") || !lstrcmpiW(name, L"_top") || !lstrcmpiW(name, L"_parent")))) {
		navigate(page, address, name);
		status = give_shared(out, frame ? &frame->content->view->base : self);
	} else if ((browser = browser_of(of(self)))) {
		navigate(page, *address ? address : L"about:blank", L"_blank");
		IWebBrowser2_Release(browser);
	} else {
		WCHAR *const whole = join_address(page, *address ? address : L"about:blank");
		const BSTR options = is_missing(args, count, 2) ? NULL : text_of(args + 2);
		window *made = NULL;
		if (whole && SUCCEEDED(status = show_dialog(page->window, whole, NULL, NULL, options, NULL, FALSE, &made)))
			status = give_object(out, made ? &made->base : NULL);
		SysFreeString(options);
		release_memory(whole);
	}
	SysFreeString(address);
	SysFreeString(name);
	return status;
}

static void close_later(document *page, WCHAR *text)
{
	window *const view = page->view;
	IOleCommandTarget *program;
	IWebBrowser2 *browser;
	if (view->dialog) {
		PostMessageW(view->dialog, WM_CLOSE, 0, 0);
	} else if ((browser = browser_of(view))) {
		IWebBrowser2_Quit(browser);
		IWebBrowser2_Release(browser);
	} else if (page->site && SUCCEEDED(IOleClientSite_QueryInterface(page->site, &IID_IOleCommandTarget, (void **)&program))) {
		IOleCommandTarget_Exec(program, NULL, OLECMDID_CLOSE, OLECMDEXECOPT_DONTPROMPTUSER, NULL, NULL);
		IOleCommandTarget_Release(program);
	}
}

void close_window(window *view)
{
	if (view->closed)
		return;
	view->closed = TRUE;
	do_later(view->page, close_later, NULL);
}

static HRESULT do_close(object *self, VARIANT *args, int count, VARIANT *out)
{
	/* Only the page around closes. */
	if (!of(self)->page->outer)
		close_window(of(self));
	return S_OK;
}

static HRESULT go_there(object *self, VARIANT *args, int count, VARIANT *out) { return count ? put_location(self, args) : E_INVALIDARG; }

static HRESULT run_text(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR text = count ? text_of(args) : NULL, tongue = is_missing(args, count, 1) ? NULL : text_of(args + 1);
	const BOOL done = text && run_script(of(self)->page, tongue, text, 0);
	SysFreeString(text);
	SysFreeString(tongue);
	return done ? S_OK : text ? HRESULT_FROM_WIN32(ERROR_INVALID_FUNCTION) | 0x80020000 : E_INVALIDARG;
}

static HRESULT take_focus(object *self, VARIANT *args, int count, VARIANT *out)
{
	document *const page = of(self)->page;
	if (page->window && GetFocus() != page->window) {
		if (of(self)->dialog)
			SetForegroundWindow(of(self)->dialog);
		SetFocus(page->window);
	}
	return S_OK;
}

static HRESULT lose_focus(object *self, VARIANT *args, int count, VARIANT *out)
{
	set_focus(of(self)->page, NULL);
	return S_OK;
}

static HRESULT scroll(object *self, VARIANT *args, int count, VARIANT *out)
{
	scroll_view_to(of(self)->page, count ? number_of(args, 0) : 0, count > 1 ? number_of(args + 1, 0) : 0);
	return S_OK;
}

static HRESULT scroll_more(object *self, VARIANT *args, int count, VARIANT *out)
{
	document *const page = of(self)->page;
	scroll_view_to(page, page->scroll_x + (count ? number_of(args, 0) : 0), page->scroll_y + (count > 1 ? number_of(args + 1, 0) : 0));
	return S_OK;
}

/* Only a window the page owns moves: that of a dialog or of an application. */
static HRESULT place_window(object *self, VARIANT *args, int count, BOOL moves, BOOL more)
{
	const document *page = of(self)->page;
	RECT box;
	int first = count ? number_of(args, 0) : 0, second = count > 1 ? number_of(args + 1, 0) : 0;
	while (page->outer)
		page = page->outer;
	if (!page->view->dialog)
		return S_OK;
	GetWindowRect(page->view->dialog, &box);
	if (more) {
		first += moves ? box.left : box.right - box.left;
		second += moves ? box.top : box.bottom - box.top;
	}
	SetWindowPos(page->view->dialog, NULL, first, second, first, second, SWP_NOZORDER | SWP_NOACTIVATE | (moves ? SWP_NOSIZE : SWP_NOMOVE));
	return S_OK;
}

static HRESULT move_to(object *self, VARIANT *args, int count, VARIANT *out) { return place_window(self, args, count, TRUE, FALSE); }
static HRESULT move_by(object *self, VARIANT *args, int count, VARIANT *out) { return place_window(self, args, count, TRUE, TRUE); }
static HRESULT resize_to(object *self, VARIANT *args, int count, VARIANT *out) { return place_window(self, args, count, FALSE, FALSE); }
static HRESULT resize_by(object *self, VARIANT *args, int count, VARIANT *out) { return place_window(self, args, count, FALSE, TRUE); }

static HRESULT print_page(object *self, VARIANT *args, int count, VARIANT *out)
{
	document *const page = of(self)->page;
	IOleCommandTarget *program;
	if (page->site && SUCCEEDED(IOleClientSite_QueryInterface(page->site, &IID_IOleCommandTarget, (void **)&program))) {
		IOleCommandTarget_Exec(program, NULL, OLECMDID_PRINT, OLECMDEXECOPT_PROMPTUSER, NULL, NULL);
		IOleCommandTarget_Release(program);
	}
	return S_OK;
}

static HRESULT open_help(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR address = count ? text_of(args) : NULL;
	WCHAR *const whole = address ? join_address(of(self)->page, address) : NULL;
	const HINSTANCE done = whole ? ShellExecuteW(of(self)->page->window, L"open", whole, NULL, NULL, SW_SHOWNORMAL) : NULL;
	release_memory(whole);
	SysFreeString(address);
	return (INT_PTR)done > 32 ? S_OK : E_FAIL;
}

static HRESULT enumerate_frames(object *self, VARIANT *out)
{
	VARIANT *values;
	int count = 0, index;
	while (frame_at(of(self)->page, count))
		++count;
	if (!(values = allocate((count + 1) * sizeof *values)))
		return E_OUTOFMEMORY;
	for (index = 0; index < count; ++index)
		give_shared(values + index, &frame_at(of(self)->page, index)->content->view->base);
	return give_enumerator(out, values, count);
}

static const member window_members[] = {
	{L"item", .call = frame_item}, {L"length", frame_count}, {L"frames", get_self}, {L"_newEnum", enumerate_frames}, {L"self", get_self},
	{L"window", get_self}, {L"parent", get_parent}, {L"top", get_top}, {L"document", get_document}, {L"location", get_location, put_location},
	{L"history", get_history}, {L"navigator", get_navigator}, {L"clientInformation", get_navigator}, {L"screen", get_screen},
	{L"clipboardData", get_clip_data}, {L"localStorage", get_local}, {L"sessionStorage", get_session}, {L"Image", get_image}, {L"Option", get_option},
	{L"XMLHttpRequest", get_request}, {L"event", get_event}, {L"external", get_external}, {L"closed", get_closed}, {L"opener", get_nothing, ignore},
	{L"name", get_name, put_name}, {L"status", get_status, put_status}, {L"defaultStatus", get_status, put_status},
	{L"offscreenBuffering", get_closed, ignore}, {L"frameElement", get_frame_element}, {L"screenLeft", get_screen_left}, {L"screenTop", get_screen_top},
	{L"innerWidth", get_inner_width}, {L"innerHeight", get_inner_height}, {L"pageXOffset", get_page_x}, {L"pageYOffset", get_page_y},
	{L"dialogArguments", get_arguments}, {L"returnValue", get_result, put_result}, {L"alert", .call = say}, {L"confirm", .call = ask},
	{L"prompt", .call = ask_words}, {L"open", .call = open_window}, {L"close", .call = do_close}, {L"navigate", .call = go_there},
	{L"showModalDialog", .call = modal_dialog}, {L"showModelessDialog", .call = modeless_dialog}, {L"showHelp", .call = open_help},
	{L"setTimeout", .call = set_timeout}, {L"setInterval", .call = set_interval}, {L"clearTimeout", .call = clear_timer},
	{L"clearInterval", .call = clear_timer}, {L"execScript", .call = run_text}, {L"focus", .call = take_focus}, {L"blur", .call = lose_focus},
	{L"scroll", .call = scroll}, {L"scrollTo", .call = scroll}, {L"scrollBy", .call = scroll_more}, {L"moveTo", .call = move_to},
	{L"moveBy", .call = move_by}, {L"resizeTo", .call = resize_to}, {L"resizeBy", .call = resize_by}, {L"print", .call = print_page},
	{L"attachEvent", .call = attach_event}, {L"detachEvent", .call = detach_event}, {L"addEventListener", .call = attach_event},
	{L"removeEventListener", .call = detach_event}, {L"toString", .call = object_word}, {0}};

static const face *const window_faces[] = {&face_IHTMLWindow2, &face_IHTMLWindow3, &face_IHTMLWindow4, &face_IHTMLWindow5, &face_IHTMLWindow6,
	&face_IHTMLFramesCollection2, &face_service_provider, NULL};
static const member *const window_tables[] = {window_members, NULL};
static const IID *const window_events[] = {&DIID_HTMLWindowEvents2, &DIID_HTMLWindowEvents, NULL};

static void destroy_window(object *self)
{
	window *const view = of(self);
	close_timers(view);
	release_memory(view->name);
	release_memory(view->status);
	VariantClear(&view->dialog_arguments);
	VariantClear(&view->result);
	if (view->location) {
		/* Its address is that of nowhere from here on, and it lets go of no window. */
		window *const none = nowhere()->view;
		if (none != view) {
			object_add(&none->base);
			((aspect *)view->location)->view = none;
		}
		object_drop(view->location);
	}
}

static class_info window_class = {window_faces, window_tables, destroy_window, find_name, store_name, window_events, TRUE, .has = has_name, .call = call_name};

window *window_create(document *page)
{
	window *const made = object_create(&window_class, sizeof *made);
	if (made) {
		made->page = page;
		VariantInit(&made->dialog_arguments);
		VariantInit(&made->result);
	}
	return made;
}
