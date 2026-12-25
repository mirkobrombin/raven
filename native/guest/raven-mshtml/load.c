/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: how a page comes from an address, a stream or a program, and how it goes on to another. */
#include "page.h"
#include <wininet.h>

/* ---- addresses ---- */

/* The place after "res://module/" of an address of a resource. */
static const WCHAR *resource_path(const WCHAR *address)
{
	const WCHAR *at = address + 6, *slash = NULL;
	/* The module may be a whole path, with a drive and slashes of either kind; its name ends the part before the resource. */
	for (; *at && *at != '?' && *at != '#'; ++at)
		if (*at == '/') {
			const WCHAR *dot = at;
			while (dot > address + 6 && dot[-1] != '.' && dot[-1] != '/' && dot[-1] != '\\')
				--dot;
			slash = slash ? slash : at;
			if (dot > address + 6 && dot[-1] == '.' && at - dot <= 4)
				return at + 1;
		}
	return slash ? slash + 1 : at;
}

static BOOL has_scheme(const WCHAR *address)
{
	int length = 0;
	while (IsCharAlphaNumericW(address[length]) || address[length] == '+' || address[length] == '-' || address[length] == '.')
		++length;
	return length > 1 && address[length] == ':';
}

WCHAR *join_address(document *page, const WCHAR *address)
{
	const WCHAR *base = page->base_address ? page->base_address : page->address;
	WCHAR *made;
	DWORD length = 0;
	while (page->outer && (!base || !StrCmpNIW(base, L"about:", 6))) {
		page = page->outer;
		base = page->base_address ? page->base_address : page->address;
	}
	address += StrSpnW(address, L" \t\r\n");
	if (!base || has_scheme(address) || !StrCmpNIW(base, L"about:", 6))
		return copy_text(address);
	if (!StrCmpNIW(base, L"res://", 6)) {
		builder text = {0};
		const WCHAR *const path = resource_path(base), *const last = StrRChrW(path, NULL, '/');
		add_part(&text, base, (int)((*address == '/' || !last ? path : *address == '#' ? base + StrCSpnW(base, L"#") : last + 1) - base));
		add_text(&text, *address == '/' ? address + 1 : address);
		return text.text;
	}
	if (!(made = allocate(4096 * sizeof *made)))
		return NULL;
	if (FAILED(CoInternetCombineUrl(base, address, URL_ESCAPE_SPACES_ONLY, made, 4096, &length, 0)))
		lstrcpynW(made, address, 4096);
	return made;
}

/* ---- bytes and text ---- */

static BYTE *read_stream(IStream *from, DWORD *size)
{
	DWORD room = 0x4000, used = 0, got;
	BYTE *made = allocate(room);
	while (made && SUCCEEDED(IStream_Read(from, made + used, room - used - 2, &got)) && got) {
		used += got;
		if (room - used < 0x1000) {
			BYTE *const grown = resize(made, room * 2);
			if (!grown)
				break;
			made = grown;
			room *= 2;
		}
	}
	*size = used;
	return made;
}

static BYTE *fetch_resource(const WCHAR *address, DWORD *size)
{
	const WCHAR *const path = resource_path(address);
	const int length = (int)(path - address) - 7;
	WCHAR *const file = copy_part(address + 6, length > 0 ? length : 0), *const name = copy_part(path, StrCSpnW(path, L"?#")), *const slash = name ?
		StrChrW(name, '/') : NULL;
	HMODULE library = file ? GetModuleHandleW(file) : NULL;
	const HMODULE loaded = library || !file ? NULL : LoadLibraryExW(file, NULL, LOAD_LIBRARY_AS_DATAFILE);
	HRSRC found = NULL;
	BYTE *made = NULL;
	if (!library)
		library = loaded;
	if (name)
		UrlUnescapeW(name, NULL, NULL, URL_UNESCAPE_INPLACE);
	if (library && name) {
		/* A type may come before the name; numbers stand for themselves. */
		const WCHAR *const own = slash ? slash + 1 : name;
		const WCHAR *kind = (const WCHAR *)RT_HTML;
		const WCHAR *which = *own && !own[StrSpnW(own, L"0123456789")] ? MAKEINTRESOURCEW(StrToIntW(own)) : own;
		if (slash) {
			*slash = 0;
			kind = *name && !name[StrSpnW(name, L"0123456789")] ? MAKEINTRESOURCEW(StrToIntW(name)) : *name == '#' ? MAKEINTRESOURCEW(StrToIntW(name + 1)) : name;
		}
		if (*own == '#')
			which = MAKEINTRESOURCEW(StrToIntW(own + 1));
		found = FindResourceW(library, which, kind);
		if (!found && !slash)
			found = FindResourceW(library, which, (const WCHAR *)RT_RCDATA);
	}
	if (found) {
		*size = SizeofResource(library, found);
		if ((made = allocate(*size + 2)))
			CopyMemory(made, LockResource(LoadResource(library, found)), *size);
	}
	if (loaded)
		FreeLibrary(loaded);
	release_memory(file);
	release_memory(name);
	return made;
}

static const WCHAR *kind_by_name(const WCHAR *address)
{
	static const struct {
		const WCHAR *end, *kind;
	} kinds[] = {{L".txt", L"text/plain"}, {L".gif", L"image/gif"}, {L".jpg", L"image/jpeg"}, {L".jpeg", L"image/jpeg"}, {L".png", L"image/png"},
		{L".bmp", L"image/bmp"}, {L".css", L"text/css"}, {L".js", L"text/javascript"}};
	const int length = StrCSpnW(address, L"?#");
	int index;
	for (index = 0; index < ARRAYSIZE(kinds); ++index) {
		const int own = lstrlenW(kinds[index].end);
		if (length > own && !StrCmpNIW(address + length - own, kinds[index].end, own))
			return kinds[index].kind;
	}
	return L"text/html";
}

BYTE *fetch(const WCHAR *address, DWORD *size, WCHAR **kind)
{
	IStream *stream = NULL;
	BYTE *made = NULL;
	*size = 0;
	if (kind)
		*kind = copy_text(kind_by_name(address));
	if (!StrCmpNIW(address, L"about:", 6)) {
		/* What follows is the page itself, unless it is one of the names. */
		const WCHAR *const text = address + 6;
		char *own;
		if (!StrChrW(text, '<'))
			return allocate(2);
		if ((own = narrow(text, -1))) {
			*size = lstrlenA(own);
			UrlUnescapeA(own, NULL, NULL, URL_UNESCAPE_INPLACE);
			*size = lstrlenA(own);
		}
		if (kind) {
			release_memory(*kind);
			*kind = copy_text(L"text/html; charset=utf-8");
		}
		return (BYTE *)own;
	}
	if (!StrCmpNIW(address, L"res://", 6))
		return fetch_resource(address, size);
	if (SUCCEEDED(URLOpenBlockingStreamW(NULL, address, &stream, 0, NULL)) && stream) {
		made = read_stream(stream, size);
		IStream_Release(stream);
	}
	return made;
}

static UINT page_of_name(const char *name, int length)
{
	static const struct {
		const char *name;
		UINT page;
	} pages[] = {{"utf-8", 65001}, {"utf8", 65001}, {"us-ascii", 1252}, {"ascii", 1252}, {"iso-8859-1", 1252}, {"iso-8859-9", 1254}, {"latin1", 1252},
		{"shift_jis", 932}, {"shift-jis", 932}, {"x-sjis", 932}, {"gb2312", 936}, {"gbk", 936}, {"gb18030", 54936}, {"big5", 950}, {"euc-kr", 949},
		{"ks_c_5601-1987", 949}, {"euc-jp", 51932}, {"iso-2022-jp", 50220}, {"koi8-r", 20866}, {"koi8-u", 21866}, {"utf-16", 1200}, {"unicode", 1200},
		{"utf-16le", 1200}, {"utf-16be", 1201}, {"macintosh", 10000}};
	int index;
	for (index = 0; index < ARRAYSIZE(pages); ++index)
		if (lstrlenA(pages[index].name) == length && !StrCmpNIA(pages[index].name, name, length))
			return pages[index].page;
	if (length > 9 && !StrCmpNIA(name, "iso-8859-", 9))
		return 28590 + StrToIntA(name + 9);
	if (length > 8 && !StrCmpNIA(name, "windows-", 8))
		return StrToIntA(name + 8);
	if (length > 2 && !StrCmpNIA(name, "cp", 2))
		return StrToIntA(name + 2);
	return 0;
}

/* The code page that "charset=" names in a text. */
static UINT named_page(const char *text, const char *end)
{
	for (; text + 8 < end; ++text)
		if ((*text == 'c' || *text == 'C') && !StrCmpNIA(text, "charset", 7)) {
			const char *at = text + 7;
			int length = 0;
			while (at < end && (*at == ' ' || *at == '=' || *at == '"' || *at == '\''))
				++at;
			while (at + length < end && at[length] && !StrChrA(" \"';>/\r\n", at[length]))
				++length;
			if (at > text + 7 && page_of_name(at, length))
				return page_of_name(at, length);
		}
	return 0;
}

static BOOL is_utf8(const BYTE *bytes, DWORD size)
{
	return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)bytes, size, NULL, 0) != 0;
}

WCHAR *decode_text(const BYTE *bytes, DWORD size, const WCHAR *kind, UINT *found)
{
	UINT page = 0;
	WCHAR *made;
	if (size >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf) {
		page = CP_UTF8;
		bytes += 3;
		size -= 3;
	} else if (size >= 2 && bytes[0] == 0xff && bytes[1] == 0xfe) {
		page = 1200;
		bytes += 2;
		size -= 2;
	} else if (size >= 2 && bytes[0] == 0xfe && bytes[1] == 0xff) {
		page = 1201;
		bytes += 2;
		size -= 2;
	} else {
		char *const own = kind ? narrow(kind, -1) : NULL;
		if (own)
			page = named_page(own, own + lstrlenA(own));
		release_memory(own);
		/* A page may say itself what it is written in; it is not then in UTF-16, or this could not be read. */
		if (!page)
			page = named_page((const char *)bytes, (const char *)bytes + (size < 2048 ? size : 2048));
		if (page == 1200 && size > 1 && bytes[0] && bytes[1])
			page = 0;
		if (!page && size > 3 && bytes[0] == '<' && !bytes[1])
			page = 1200;
		if (!page || !IsValidCodePage(page == 1200 || page == 1201 ? CP_ACP : page))
			page = size && !is_utf8(bytes, size) ? CP_ACP : CP_UTF8;
	}
	if (found)
		*found = page;
	if (page != 1200 && page != 1201)
		return widen((const char *)bytes, (int)size, page);
	if ((made = copy_part((const WCHAR *)bytes, (int)(size / 2))) && page == 1201) {
		DWORD index;
		for (index = 0; index < size / 2; ++index)
			made[index] = (WCHAR)(made[index] << 8 | made[index] >> 8);
	}
	return made;
}

/* ---- pages ---- */

void set_ready_state(document *page, int state)
{
	if (page->ready == state)
		return;
	page->ready = state;
	fire_simple(&page->base.base, L"readystatechange");
	notify_property(&page->base.base, DISPID_READYSTATE);
}

void clear_page(document *page, BOOL keep_scripts)
{
	if (page->ready == 4)
		fire_simple(&page->view->base, L"unload");
	page->closing = !keep_scripts;
	close_fields(page);
	if (!keep_scripts) {
		close_timers(page->view);
		drop_listeners(&page->view->base);
		close_scripts(page);
	}
	node_release_tree(&page->base);
	html_free(page->layout);
	page->layout = NULL;
	page->number_count = 0;
	close_pictures(page);
	release_memory(page->written.text);
	ZeroMemory(&page->written, sizeof page->written);
	release_memory(page->base_address);
	page->base_address = NULL;
	page->scroll_x = page->scroll_y = 0;
	page->active = page->hovered = page->pressed = page->selected_from = page->writing = NULL;
	page->unparsed = page->closing = FALSE;
	page->stale = TRUE;
}

static void read_head(document *page)
{
	node *one;
	for (one = &page->base; one; one = node_after(one, &page->base))
		if (is_tag(one, L"base") && attribute_of(one, L"href") && !page->base_address) {
			WCHAR *const whole = join_address(page, attribute_of(one, L"href"));
			page->base_address = whole;
		}
}

static void parse_page(document *page, const WCHAR *markup)
{
	parse_into(&page->base, NULL, markup, TRUE);
	read_head(page);
}

void finish_loading(document *page)
{
	object_add(&page->base.base);
	set_ready_state(page, 3);
	run_scripts(page, &page->base);
	page->loading = FALSE;
	bind_scripts(page);
	start_parts(page, &page->base);
	ole_navigated(page);
	set_ready_state(page, 4);
	fire_simple(&page->view->base, L"load");
	if (page->frame) {
		fire_simple(&page->frame->base, L"load");
		page_changed(page->outer);
	}
	ole_ready(page);
	refresh_view(page);
	object_drop(&page->base.base);
}

void load_text(document *page, const WCHAR *markup, const WCHAR *address)
{
	WCHAR *const own = copy_text(address);
	object_add(&page->base.base);
	clear_page(page, FALSE);
	if (own) {
		release_memory(page->address);
		page->address = own;
	}
	page->loading = TRUE;
	set_ready_state(page, 1);
	parse_page(page, markup);
	finish_loading(page);
	/* A page is shown from the place its address names. */
	if (page->address && StrChrW(page->address, '#')) {
		node *const place = find_by_id(page, StrChrW(page->address, '#') + 1, TRUE);
		if (place)
			scroll_into_view(place, TRUE);
	}
	object_drop(&page->base.base);
}

void settle(document *page)
{
	WCHAR *text;
	if (!page->unparsed)
		return;
	page->unparsed = FALSE;
	node_release_tree(&page->base);
	/* The text stays: more of it may come, and then the whole is read anew. */
	if ((text = copy_text(page->written.text ? page->written.text : L"")))
		parse_page(page, text);
	release_memory(text);
	page_changed(page);
}

static void load_now(document *page, WCHAR *address)
{
	DWORD size = 0;
	WCHAR *kind = NULL, *text = NULL;
	BYTE *const bytes = fetch(address, &size, &kind);
	builder whole = {0};
	if (!bytes) {
		add_text(&whole, L"<html><head><title>Not found</title></head><body><h3>The page cannot be shown</h3><p>");
		add_text(&whole, address);
		add_text(&whole, L"</p></body></html>");
	} else if (kind && !StrCmpNIW(kind, L"image/", 6)) {
		add_text(&whole, L"<html><body><img src=\"");
		add_text(&whole, address);
		add_text(&whole, L"\"></body></html>");
	} else if ((text = decode_text(bytes, size, kind, &page->code_page)) && kind && !StrCmpNIW(kind, L"text/plain", 10)) {
		const WCHAR *at;
		add_text(&whole, L"<html><body><pre>");
		for (at = text; *at; ++at)
			if (*at == '<')
				add_text(&whole, L"&lt;");
			else if (*at == '&')
				add_text(&whole, L"&amp;");
			else
				add_char(&whole, *at);
		add_text(&whole, L"</pre></body></html>");
	}
	load_text(page, whole.text ? whole.text : text ? text : L"", address);
	release_memory(whole.text);
	release_memory(text);
	release_memory(bytes);
	release_memory(kind);
}

HRESULT load_address(document *page, const WCHAR *address, IBindCtx *context)
{
	WCHAR *const own = copy_text(address);
	if (!own)
		return E_OUTOFMEMORY;
	release_memory(page->address);
	page->address = copy_text(address);
	set_ready_state(page, 1);
	do_later(page, load_now, own);
	return S_OK;
}

static void show_text(document *page, WCHAR *text) { load_text(page, text, NULL); }

HRESULT load_stream(document *page, IStream *stream)
{
	DWORD size;
	BYTE *const bytes = read_stream(stream, &size);
	WCHAR *const text = bytes ? decode_text(bytes, size, NULL, &page->code_page) : NULL;
	release_memory(bytes);
	if (!text)
		return E_OUTOFMEMORY;
	set_ready_state(page, 1);
	do_later(page, show_text, text);
	return S_OK;
}

/* Whoever loads the page may have a say in the request, as when it carries the fields of a form. */
static BOOL has_callback(IBindCtx *context)
{
	IUnknown *callback = NULL;
	if (!context || FAILED(IBindCtx_GetObjectParam(context, (LPOLESTR)L"_BSCB_Holder_", &callback)) || !callback)
		return FALSE;
	IUnknown_Release(callback);
	return TRUE;
}

HRESULT load_moniker(document *page, IMoniker *moniker, IBindCtx *context)
{
	IBindCtx *own = NULL;
	LPOLESTR name = NULL;
	IStream *stream = NULL;
	HRESULT status;
	if (!context && FAILED(status = CreateBindCtx(0, &own)))
		return status;
	status = IMoniker_GetDisplayName(moniker, context ? context : own, NULL, &name);
	if (page->moniker)
		IMoniker_Release(page->moniker);
	page->moniker = moniker;
	IMoniker_AddRef(moniker);
	/* A moniker of the program's own, such as one over memory, gives the bytes itself. */
	if (SUCCEEDED(status) && name && !has_scheme(name))
		status = E_FAIL;
	if (SUCCEEDED(status) && name && StrCmpNIW(name, L"about:", 6) && StrCmpNIW(name, L"res:", 4)) {
		CLSID clsid, url;
		CLSIDFromString(L"{79EAC9E0-BAF9-11CE-8C82-00AA004BA90B}", &url);
		if (FAILED(IMoniker_GetClassID(moniker, &clsid)) || !IsEqualGUID(&clsid, &url))
			status = E_FAIL;
	}
	if (SUCCEEDED(status) && has_callback(context) &&
		SUCCEEDED(IMoniker_BindToStorage(moniker, context, NULL, &IID_IStream, (void **)&stream)) && stream) {
		release_memory(page->address);
		page->address = copy_text(name);
		status = load_stream(page, stream);
		IStream_Release(stream);
	} else if (SUCCEEDED(status)) {
		status = load_address(page, name, context);
	} else if (SUCCEEDED(status = IMoniker_BindToStorage(moniker, context ? context : own, NULL, &IID_IStream, (void **)&stream)) && stream) {
		release_memory(page->address);
		page->address = copy_text(name ? name : L"about:blank");
		status = load_stream(page, stream);
		IStream_Release(stream);
	}
	CoTaskMemFree(name);
	if (own)
		IBindCtx_Release(own);
	return status;
}

/* ---- going elsewhere ---- */

static document *find_frame(document *page, const WCHAR *name)
{
	node *one;
	for (one = &page->base; one; one = node_after(one, &page->base))
		if (one->type == NODE_ELEMENT && one->content) {
			const WCHAR *const own = attribute_of(one, L"name"), *const id = attribute_of(one, L"id");
			document *found;
			if ((own && !lstrcmpiW(own, name)) || (id && !lstrcmpiW(id, name)))
				return one->content;
			if ((found = find_frame(one->content, name)))
				return found;
		}
	return NULL;
}

static void go(document *page, WCHAR *address)
{
	const WCHAR *const hash = StrChrW(address, '#');
	const int length = hash ? (int)(hash - address) : 0;
	IWebBrowser2 *browser = NULL;
	if (!StrCmpNIW(address, L"javascript:", 11)) {
		WCHAR *const text = copy_text(address + 11);
		VARIANT value;
		if (text) {
			UrlUnescapeW(text, NULL, NULL, URL_UNESCAPE_INPLACE);
			/* A script that gives text gives the next page. */
			if (SUCCEEDED(evaluate(page, L"JScript", text, &value))) {
				if (value.vt == VT_BSTR)
					load_text(page, value.bstrVal, NULL);
				VariantClear(&value);
			} else {
				run_script(page, L"JScript", text, 0);
			}
		}
		release_memory(text);
		return;
	}
	if (hash && page->address && StrCSpnW(page->address, L"#") == length && !StrCmpNIW(page->address, address, length)) {
		node *const place = find_by_id(page, hash + 1, TRUE);
		release_memory(page->address);
		page->address = copy_text(address);
		if (place)
			scroll_into_view(place, TRUE);
		else if (!hash[1])
			scroll_view_to(page, 0, 0);
		fire_simple(&page->view->base, L"hashchange");
		return;
	}
	if (page->outer) {
		load_now(page, address);
		return;
	}
	if (SUCCEEDED(site_service(page, &IID_IWebBrowserApp, &IID_IWebBrowser2, (void **)&browser))) {
		VARIANT where, none;
		VariantInit(&none);
		give_text(&where, address);
		IWebBrowser2_Navigate2(browser, &where, &none, &none, &none, &none);
		VariantClear(&where);
		IWebBrowser2_Release(browser);
		return;
	}
	/* A program that shows a page but is no browser has its links opened by one, unless it says otherwise. */
	if (page->site) {
		DOCHOSTUIINFO info = {sizeof info};
		if (!page->host_ui || FAILED(IDocHostUIHandler_GetHostInfo(page->host_ui, &info)) || !(info.dwFlags & DOCHOSTUIFLAG_ENABLE_INPLACE_NAVIGATION)) {
			ShellExecuteW(page->window, L"open", address, NULL, NULL, SW_SHOWNORMAL);
			return;
		}
	}
	load_now(page, address);
}

void navigate(document *page, const WCHAR *address, const WCHAR *target)
{
	WCHAR *whole = join_address(page, address);
	document *top = page, *where = page;
	if (!whole)
		return;
	while (top->outer)
		top = top->outer;
	if (top->host_ui && StrCmpNIW(whole, L"javascript:", 11)) {
		LPWSTR other = NULL;
		if (IDocHostUIHandler_TranslateUrl(top->host_ui, 0, whole, &other) == S_OK && other) {
			release_memory(whole);
			whole = copy_text(other);
		}
		CoTaskMemFree(other);
	}
	if (target && *target && lstrcmpiW(target, L"_self")) {
		if (!lstrcmpiW(target, L"_top"))
			where = top;
		else if (!lstrcmpiW(target, L"_parent"))
			where = page->outer ? page->outer : page;
		else if (*target == '_' || !(where = find_frame(top, target))) {
			IWebBrowser2 *browser = NULL;
			if (SUCCEEDED(site_service(top, &IID_IWebBrowserApp, &IID_IWebBrowser2, (void **)&browser))) {
				VARIANT text, none, flags;
				VariantInit(&none);
				give_text(&text, whole);
				give_number(&flags, navOpenInNewWindow);
				IWebBrowser2_Navigate2(browser, &text, &flags, &none, &none, &none);
				VariantClear(&text);
				IWebBrowser2_Release(browser);
			} else {
				ShellExecuteW(top->window, L"open", whole, NULL, NULL, SW_SHOWNORMAL);
			}
			release_memory(whole);
			return;
		}
	}
	do_later(where, go, whole);
}

static BYTE *send_form(const WCHAR *address, char *body, DWORD *size, WCHAR **kind)
{
	static const WCHAR header[] = L"Content-Type: application/x-www-form-urlencoded\r\n";
	const WCHAR *accept[] = {L"*/*", NULL};
	URL_COMPONENTSW parts = {sizeof parts};
	WCHAR host[256], path[2100], text[128];
	HINTERNET session, server = NULL, request = NULL;
	DWORD room = sizeof text, got;
	BYTE *made = NULL;
	parts.lpszHostName = host;
	parts.dwHostNameLength = ARRAYSIZE(host);
	parts.lpszUrlPath = path;
	parts.dwUrlPathLength = ARRAYSIZE(path);
	if (!InternetCrackUrlW(address, 0, 0, &parts) || (parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS))
		return NULL;
	if (!(session = InternetOpenW(L"Mozilla/4.0 (compatible; MSIE 8.0; Windows NT 6.1)", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0)))
		return NULL;
	if ((server = InternetConnectW(session, host, parts.nPort, NULL, NULL, INTERNET_SERVICE_HTTP, 0, 0)))
		request = HttpOpenRequestW(server, L"POST", *path ? path : L"/", NULL, NULL, accept, parts.nScheme == INTERNET_SCHEME_HTTPS ? INTERNET_FLAG_SECURE : 0, 0);
	if (request && HttpSendRequestW(request, header, -1, body, lstrlenA(body)) && (made = allocate(0x4000))) {
		DWORD whole = 0x4000;
		*size = 0;
		while (InternetReadFile(request, made + *size, whole - *size - 2, &got) && got) {
			BYTE *grown;
			*size += got;
			if (whole - *size < 0x1000) {
				if (!(grown = resize(made, whole * 2)))
					break;
				made = grown;
				whole *= 2;
			}
		}
		if (HttpQueryInfoW(request, HTTP_QUERY_CONTENT_TYPE, text, &room, NULL))
			*kind = copy_text(text);
	}
	if (request)
		InternetCloseHandle(request);
	if (server)
		InternetCloseHandle(server);
	InternetCloseHandle(session);
	return made;
}

/* The address and the body of the request come in one text, a line each. */
static void post_now(document *page, WCHAR *text)
{
	WCHAR *const end = StrChrW(text, '\n'), *kind = NULL, *markup;
	char *body;
	BYTE *bytes;
	DWORD size = 0;
	IWebBrowser2 *browser;
	*end = 0;
	if (!(body = narrow(end + 1, -1)))
		return;
	if (!page->outer && SUCCEEDED(site_service(page, &IID_IWebBrowserApp, &IID_IWebBrowser2, (void **)&browser))) {
		SAFEARRAY *const list = SafeArrayCreateVector(VT_UI1, 0, lstrlenA(body));
		VARIANT where, data, header, none;
		VariantInit(&none);
		VariantInit(&data);
		if (list) {
			CopyMemory(list->pvData, body, lstrlenA(body));
			data.vt = VT_ARRAY | VT_UI1;
			data.parray = list;
		}
		give_text(&where, text);
		give_text(&header, L"Content-Type: application/x-www-form-urlencoded\r\n");
		IWebBrowser2_Navigate2(browser, &where, &none, &none, &data, &header);
		VariantClear(&where);
		VariantClear(&header);
		VariantClear(&data);
		IWebBrowser2_Release(browser);
	} else if ((bytes = send_form(text, body, &size, &kind))) {
		if ((markup = decode_text(bytes, size, kind, &page->code_page)))
			load_text(page, markup, text);
		release_memory(markup);
		release_memory(bytes);
	}
	release_memory(kind);
	release_memory(body);
}

void post(document *page, const WCHAR *address, const WCHAR *target, const char *body)
{
	WCHAR *const whole = join_address(page, address), *const own = widen(body, -1, CP_UTF8);
	builder text = {0};
	document *where = page;
	if (target && *target && *target != '_') {
		document *top = page, *found;
		while (top->outer)
			top = top->outer;
		if ((found = find_frame(top, target)))
			where = found;
	} else if (target && (!lstrcmpiW(target, L"_top") || !lstrcmpiW(target, L"_parent"))) {
		while (where->outer && (where == page || !lstrcmpiW(target, L"_top")))
			where = where->outer;
	}
	add_text(&text, whole);
	add_char(&text, '\n');
	add_text(&text, own);
	release_memory(whole);
	release_memory(own);
	do_later(where, post_now, text.text);
}

/* ---- frames ---- */

void start_parts(document *page, node *top)
{
	node *one = top;
	int depth = 0;
	const document *outer;
	for (outer = page; outer; outer = outer->outer)
		++depth;
	while (one) {
		if (one->type == NODE_ELEMENT && !one->content && !one->ready && (is_tag(one, L"iframe") || is_tag(one, L"frame")) && depth < 8) {
			const WCHAR *const source = attribute_of(one, L"src");
			one->ready = TRUE;
			if ((one->content = document_create(page, one))) {
				WCHAR *const whole = source && *source ? join_address(page, source) : NULL;
				if (whole)
					load_address(one->content, whole, NULL);
				release_memory(whole);
			}
		} else if (one->type == NODE_ELEMENT && !one->held && !one->ready && (is_tag(one, L"object") || is_tag(one, L"embed"))) {
			one->ready = TRUE;
			start_object(one);
		}
		one = node_after(one, top);
	}
}
