/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: the document, the node at the top of a page, with what programs and scripts ask of it. */
#include "page.h"
#include <wininet.h>

static document *of(object *self) { return (document *)self; }

static node *first_tag(document *page, const WCHAR *name)
{
	node *one;
	for (one = &page->base; one; one = node_after(one, &page->base))
		if (is_tag(one, name))
			return one;
	return NULL;
}

static node *body_of(document *page)
{
	const node *const reading = page->loading && page->writing && !attribute_of(page->writing, L"defer") ? page->writing : NULL;
	node *one;
	/* A script of the head runs before the page is read that far. */
	for (one = &page->base; one && one != reading; one = node_after(one, &page->base))
		if (is_tag(one, L"body") || is_tag(one, L"frameset"))
			return one;
	return NULL;
}

/* ---- the lists of a page ---- */

static BOOL match_named(const node *one, const WCHAR *what)
{
	const WCHAR *const name = attribute_of(one, L"name"), *const id = attribute_of(one, L"id");
	return one->type == NODE_ELEMENT && ((name && !lstrcmpiW(name, what)) || (id && !lstrcmpiW(id, what)));
}

static BOOL match_link(const node *one, const WCHAR *what)
{
	return (is_tag(one, L"a") || is_tag(one, L"area")) && attribute_of(one, L"href");
}

static BOOL match_anchor(const node *one, const WCHAR *what) { return is_tag(one, L"a") && attribute_of(one, L"name"); }
static BOOL match_applet(const node *one, const WCHAR *what) { return is_tag(one, L"applet") || is_tag(one, L"object"); }

#define PAGE_LIST(name, test, what) \
	static HRESULT get_##name(object *self, VARIANT *out) { return give_matches(out, &of(self)->base, test, what, TRUE); }

PAGE_LIST(all, match_all, NULL)
PAGE_LIST(images, match_tag, L"img")
PAGE_LIST(links, match_link, NULL)
PAGE_LIST(forms, match_tag, L"form")
PAGE_LIST(anchors, match_anchor, NULL)
PAGE_LIST(applets, match_applet, NULL)
PAGE_LIST(scripts, match_tag, L"script")
PAGE_LIST(embeds, match_tag, L"embed")

static HRESULT get_sheets(object *self, VARIANT *out) { return give_sheets(out, of(self)); }

/* ---- its elements ---- */

static HRESULT get_body(object *self, VARIANT *out) { return give_node(out, body_of(of(self))); }
static HRESULT get_head(object *self, VARIANT *out) { return give_node(out, first_tag(of(self), L"head")); }
static HRESULT get_root(object *self, VARIANT *out) { return give_node(out, first_tag(of(self), L"html")); }

static HRESULT get_active(object *self, VARIANT *out)
{
	return give_node(out, of(self)->active ? of(self)->active : body_of(of(self)));
}

static HRESULT get_doctype(object *self, VARIANT *out)
{
	node *one = of(self)->base.first;
	while (one && one->type != NODE_DOCUMENT_TYPE)
		one = one->next;
	return give_node(out, one);
}

static HRESULT by_id(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR id = count ? text_of(args) : NULL;
	const HRESULT status = give_node(out, find_by_id(of(self), id, FALSE));
	SysFreeString(id);
	return status;
}

static HRESULT by(object *self, VARIANT *args, int count, VARIANT *out, matches test)
{
	const BSTR name = count ? text_of(args) : SysAllocString(L"");
	const HRESULT status = give_matches(out, &of(self)->base, test, name, TRUE);
	SysFreeString(name);
	return status;
}

static HRESULT by_name(object *self, VARIANT *args, int count, VARIANT *out) { return by(self, args, count, out, match_named); }
static HRESULT by_tag(object *self, VARIANT *args, int count, VARIANT *out) { return by(self, args, count, out, match_tag); }
static HRESULT by_class(object *self, VARIANT *args, int count, VARIANT *out) { return by(self, args, count, out, match_class); }
static HRESULT select_all(object *self, VARIANT *args, int count, VARIANT *out) { return by(self, args, count, out, match_selector); }

static HRESULT select_one(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR selector = count ? text_of(args) : SysAllocString(L"");
	node *one = &of(self)->base;
	while (one && !(one->type == NODE_ELEMENT && match_selector(one, selector)))
		one = node_after(one, &of(self)->base);
	SysFreeString(selector);
	return give_node(out, one);
}

static HRESULT at_point(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const found = count > 1 ? element_at(of(self), number_of(args, 0), number_of(args + 1, 0)) : NULL;
	return give_node(out, found);
}

/* ---- new nodes ---- */

static HRESULT make_element(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = count ? text_of(args) : SysAllocString(L"");
	node *made = NULL;
	HRESULT status = E_INVALIDARG;
	if (*name == '<') {
		/* This browser takes a whole tag, with its attributes. */
		node *const holder = node_create(of(self), NODE_DOCUMENT_FRAGMENT, NULL);
		if (holder && parse_into(holder, NULL, name, FALSE) && (made = holder->first)) {
			while (made && made->type != NODE_ELEMENT)
				made = made->next;
			if (made) {
				object_add(&made->base);
				node_remove(made);
			}
		}
		if (holder)
			object_drop(&holder->base);
	} else if (*name && !name[StrCSpnW(name, L"< >\"'/=\t\r\n")]) {
		CharLowerW(name);
		made = node_create(of(self), NODE_ELEMENT, name);
	}
	if (made)
		status = give_object(out, &made->base);
	SysFreeString(name);
	return status;
}

static HRESULT make_node(object *self, int type, VARIANT *args, int count, VARIANT *out)
{
	const BSTR text = count ? text_of(args) : SysAllocString(L"");
	node *const made = node_create(of(self), type, type == NODE_DOCUMENT_FRAGMENT ? NULL : text);
	SysFreeString(text);
	return made ? give_object(out, &made->base) : E_OUTOFMEMORY;
}

static HRESULT make_text(object *self, VARIANT *args, int count, VARIANT *out) { return make_node(self, NODE_TEXT, args, count, out); }
static HRESULT make_comment(object *self, VARIANT *args, int count, VARIANT *out) { return make_node(self, NODE_COMMENT, args, count, out); }
static HRESULT make_fragment(object *self, VARIANT *args, int count, VARIANT *out) { return make_node(self, NODE_DOCUMENT_FRAGMENT, args, count, out); }

/* An attribute has to be of some element; one made alone belongs to one nobody sees. */
static HRESULT make_attribute(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = count ? text_of(args) : NULL;
	node *const holder = name && *name ? node_create(of(self), NODE_ELEMENT, L"span") : NULL;
	HRESULT status = E_INVALIDARG;
	VARIANT list;
	if (holder) {
		set_attribute(holder, name, L"");
		if (SUCCEEDED(status = give_attributes(&list, holder))) {
			VARIANT which;
			give_text(&which, name);
			status = object_call(object_from((IUnknown *)list.pdispVal), member_index(L"getNamedItem", TRUE), &which, 1, out);
			VariantClear(&which);
			VariantClear(&list);
		}
		object_drop(&holder->base);
	}
	SysFreeString(name);
	return status;
}

static HRESULT import_node(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const from = count ? node_of(args) : NULL, *made;
	builder text = {0};
	if (!from || from->type == NODE_DOCUMENT)
		return E_INVALIDARG;
	if (from->type != NODE_ELEMENT)
		return (made = node_create(of(self), from->type, from->text)) ? give_object(out, &made->base) : E_OUTOFMEMORY;
	made = node_create(of(self), NODE_ELEMENT, from->text);
	if (made) {
		int index;
		for (index = 0; index < from->attribute_count; ++index)
			set_attribute(made, from->attributes[index].name, from->attributes[index].value);
		if (count > 1 && flag_of(args + 1)) {
			write_markup(from, FALSE, &text);
			parse_into(made, NULL, text.text ? text.text : L"", FALSE);
			release_memory(text.text);
		}
	}
	return made ? give_object(out, &made->base) : E_OUTOFMEMORY;
}

static HRESULT make_sheet(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR address = is_missing(args, count, 0) ? NULL : text_of(args);
	const HRESULT status = add_sheet(of(self), address, is_missing(args, count, 1) ? -1 : number_of(args + 1, -1), out);
	SysFreeString(address);
	return status;
}

static HRESULT make_event(object *self, VARIANT *args, int count, VARIANT *out) { return blank_event(of(self)->view, out); }

static HRESULT send_event(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = count ? text_of(args) : NULL;
	const BOOL done = name && fire_simple(self, StrCmpNIW(name, L"on", 2) ? name : name + 2);
	SysFreeString(name);
	return give_flag(out, done);
}

/* ---- what is written into it ---- */

static void finish_written(document *page, WCHAR *text)
{
	settle(page);
	/* The scripts of what a program wrote and never closed run too. */
	if (page->opened && !page->running)
		run_scripts(page, &page->base);
}

static void open_page(document *page)
{
	clear_page(page, page->running > 0);
	page->opened = TRUE;
	page->quirks = TRUE;
	set_ready_state(page, 1);
}

static void take_written(document *page, const WCHAR *text)
{
	const BOOL first = !page->unparsed;
	if (page->writing || page->loading) {
		add_text(&page->written, text);
		return;
	}
	if (!page->opened)
		open_page(page);
	add_text(&page->written, text);
	page->unparsed = TRUE;
	refresh_view(page);
	if (first)
		do_later(page, finish_written, NULL);
}

static HRESULT write_values(document *page, const VARIANT *args, int count, BOOL line)
{
	int index;
	for (index = 0; index < count; ++index) {
		if (args[index].vt == (VT_ARRAY | VT_VARIANT) || args[index].vt == (VT_ARRAY | VT_VARIANT | VT_BYREF)) {
			SAFEARRAY *const list = args[index].vt & VT_BYREF ? *args[index].pparray : args[index].parray;
			VARIANT *values;
			if (list && list->cDims == 1 && SUCCEEDED(SafeArrayAccessData(list, (void **)&values))) {
				write_values(page, values, list->rgsabound[0].cElements, FALSE);
				SafeArrayUnaccessData(list);
			}
		} else {
			const BSTR text = text_of(args + index);
			take_written(page, text ? text : L"");
			SysFreeString(text);
		}
	}
	if (line)
		take_written(page, L"\r\n");
	return S_OK;
}

static HRESULT do_write(object *self, VARIANT *args, int count, VARIANT *out) { return write_values(of(self), args, count, FALSE); }
static HRESULT do_writeln(object *self, VARIANT *args, int count, VARIANT *out) { return write_values(of(self), args, count, TRUE); }

static HRESULT do_open(object *self, VARIANT *args, int count, VARIANT *out)
{
	/* With an address it is the window's own. */
	if (count > 2 && !is_missing(args, count, 1) && args[1].vt == VT_BSTR && *args[1].bstrVal)
		return object_call(&of(self)->view->base, MEMBER_open, args, count, out);
	if (!of(self)->writing && !of(self)->loading)
		open_page(of(self));
	return give_shared(out, self);
}

static HRESULT do_close(object *self, VARIANT *args, int count, VARIANT *out)
{
	document *const page = of(self);
	if (!page->opened || page->writing || page->loading)
		return S_OK;
	object_add(self);
	settle(page);
	page->opened = FALSE;
	release_memory(page->written.text);
	ZeroMemory(&page->written, sizeof page->written);
	page->loading = TRUE;
	finish_loading(page);
	object_drop(self);
	return S_OK;
}

static HRESULT do_clear(object *self, VARIANT *args, int count, VARIANT *out) { return S_OK; }

/* ---- what is known of it ---- */

static HRESULT get_title(object *self, VARIANT *out)
{
	const node *const title = first_tag(of(self), L"title");
	builder text = {0};
	const node *child;
	for (child = title ? title->first : NULL; child; child = child->next)
		if (child->type == NODE_TEXT)
			add_text(&text, child->text);
	if (text.text)
		StrTrimW(text.text, L" \t\r\n");
	give_text(out, text.text ? text.text : L"");
	release_memory(text.text);
	return S_OK;
}

static HRESULT put_title(object *self, VARIANT *value)
{
	node *title = first_tag(of(self), L"title"), *const head = first_tag(of(self), L"head"), *made;
	const BSTR text = text_of(value);
	if (!title && head && (title = node_create(of(self), NODE_ELEMENT, L"title"))) {
		node_insert(head, title, NULL);
		object_drop(&title->base);
	}
	while (title && title->first)
		node_remove(title->first);
	if (title && (made = node_create(of(self), NODE_TEXT, text))) {
		node_insert(title, made, NULL);
		object_drop(&made->base);
	}
	SysFreeString(text);
	ole_navigated(of(self));
	return S_OK;
}

static HRESULT get_state(object *self, VARIANT *out)
{
	static const WCHAR *const names[] = {L"uninitialized", L"loading", L"loaded", L"interactive", L"complete"};
	return give_text(out, names[of(self)->ready]);
}

static const WCHAR *address_of(object *self) { return of(self)->address ? of(self)->address : L"about:blank"; }
static HRESULT get_address(object *self, VARIANT *out) { return give_text(out, address_of(self)); }
static HRESULT put_address(object *self, VARIANT *value) { return object_write(&of(self)->view->base, MEMBER_location, value); }
static HRESULT get_place(object *self, VARIANT *out) { return object_read(&of(self)->view->base, MEMBER_location, out); }
static HRESULT get_window(object *self, VARIANT *out) { return give_shared(out, &of(self)->view->base); }
static HRESULT get_frames(object *self, VARIANT *out) { return give_shared(out, &of(self)->view->base); }
static HRESULT get_plugins(object *self, VARIANT *out)
{
	VARIANT browser;
	HRESULT status = object_read(&of(self)->view->base, MEMBER_navigator, &browser);
	if (SUCCEEDED(status)) {
		status = object_read_name(object_from((IUnknown *)browser.pdispVal), L"plugins", out);
		VariantClear(&browser);
	}
	return status;
}

static HRESULT get_selection(object *self, VARIANT *out) { return give_selection(out, of(self)); }
static HRESULT call_selection(object *self, VARIANT *args, int count, VARIANT *out) { return give_selection(out, of(self)); }
static HRESULT get_referrer(object *self, VARIANT *out) { return give_text(out, L""); }

static HRESULT get_protocol(object *self, VARIANT *out)
{
	const WCHAR *const address = address_of(self);
	return give_text(out, !StrCmpNIW(address, L"http:", 5) ? L"HyperText Transfer Protocol" : !StrCmpNIW(address, L"https:", 6) ?
		L"HyperText Transfer Protocol with Privacy" : !StrCmpNIW(address, L"file:", 5) ? L"File Protocol" : L"Unknown Protocol");
}

static HRESULT get_name_part(object *self, VARIANT *out)
{
	VARIANT title;
	const WCHAR *slash;
	get_title(self, &title);
	if (*title.bstrVal) {
		*out = title;
		return S_OK;
	}
	VariantClear(&title);
	slash = StrRChrW(address_of(self), NULL, '/');
	return give_text(out, slash ? slash + 1 : address_of(self));
}

static HRESULT get_modified(object *self, VARIANT *out)
{
	SYSTEMTIME now;
	WCHAR text[64];
	GetLocalTime(&now);
	wsprintfW(text, L"%02d/%02d/%04d %02d:%02d:%02d", now.wMonth, now.wDay, now.wYear, now.wHour, now.wMinute, now.wSecond);
	return give_text(out, text);
}

static HRESULT get_mime(object *self, VARIANT *out) { return give_text(out, L"HTML Document"); }

static HRESULT get_domain(object *self, VARIANT *out)
{
	return of(self)->domain ? give_text(out, of(self)->domain) : give_address_part(out, address_of(self), L"hostname");
}

/* A page may widen its domain to one its own is within. */
static HRESULT put_domain(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	VARIANT now;
	int length, whole;
	HRESULT status = E_INVALIDARG;
	get_domain(self, &now);
	length = lstrlenW(text);
	whole = lstrlenW(now.bstrVal);
	if (length && length <= whole && !lstrcmpiW(now.bstrVal + whole - length, text) &&
		(length == whole || (now.bstrVal[whole - length - 1] == '.' && StrChrW(text, '.')))) {
		release_memory(of(self)->domain);
		of(self)->domain = copy_text(text);
		status = S_OK;
	}
	VariantClear(&now);
	SysFreeString(text);
	return status;
}

static BOOL is_of_web(object *self) { return !StrCmpNIW(address_of(self), L"http", 4); }

static HRESULT get_cookie(object *self, VARIANT *out)
{
	DWORD size = 0;
	WCHAR *text;
	HRESULT status;
	if (!is_of_web(self))
		return give_text(out, of(self)->cookie ? of(self)->cookie : L"");
	if (!InternetGetCookieW(address_of(self), NULL, NULL, &size) || !(text = allocate((size + 1) * sizeof *text)))
		return give_text(out, L"");
	status = give_text(out, InternetGetCookieW(address_of(self), NULL, text, &size) ? text : L"");
	release_memory(text);
	return status;
}

static HRESULT put_cookie(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	if (is_of_web(self)) {
		InternetSetCookieW(address_of(self), NULL, text);
	} else {
		/* A page without a host keeps its own, for as long as it is there. */
		const int length = StrCSpnW(text, L";"), name = StrCSpnW(text, L"=;");
		builder made = {0};
		const WCHAR *at = of(self)->cookie;
		add_part(&made, text, length);
		while (at && *at) {
			const int own = StrCSpnW(at, L";");
			if (StrCmpNW(at, text, name) || at[name] != '=') {
				add_text(&made, L"; ");
				add_part(&made, at, own);
			}
			at += own;
			at += StrSpnW(at, L"; ");
		}
		release_memory(of(self)->cookie);
		of(self)->cookie = made.text;
	}
	SysFreeString(text);
	return S_OK;
}

static HRESULT get_charset(object *self, VARIANT *out)
{
	MIMECPINFO info;
	IMultiLanguage2 *languages;
	const WCHAR *name = L"utf-8";
	const UINT page = of(self)->code_page;
	if (of(self)->charset)
		return give_text(out, of(self)->charset);
	if (page && page != CP_UTF8 && SUCCEEDED(CoCreateInstance(&CLSID_CMultiLanguage, NULL, CLSCTX_INPROC_SERVER, &IID_IMultiLanguage2, (void **)&languages))) {
		if (SUCCEEDED(IMultiLanguage2_GetCodePageInfo(languages, page == CP_ACP ? GetACP() : page, GetUserDefaultLangID(), &info)))
			name = info.wszWebCharset;
		IMultiLanguage2_Release(languages);
	}
	return give_text(out, name);
}

static HRESULT put_charset(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	release_memory(of(self)->charset);
	of(self)->charset = copy_text(text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT get_design(object *self, VARIANT *out) { return give_text(out, of(self)->design ? L"On" : L"Inherit"); }

static HRESULT put_design(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	of(self)->design = !lstrcmpiW(text, L"on");
	SysFreeString(text);
	return S_OK;
}

static HRESULT get_mode(object *self, VARIANT *out) { return give_text(out, of(self)->quirks ? L"BackCompat" : L"CSS1Compat"); }
static HRESULT get_mode_number(object *self, VARIANT *out) { return give_number(out, of(self)->quirks ? 5 : 8); }
static HRESULT get_true(object *self, VARIANT *out) { return give_flag(out, TRUE); }
static HRESULT get_false(object *self, VARIANT *out) { return give_flag(out, FALSE); }
static HRESULT get_size(object *self, VARIANT *out)
{
	builder text = {0};
	write_markup(&of(self)->base, TRUE, &text);
	release_memory(text.text);
	return give_number(out, text.length);
}
static HRESULT get_null(object *self, VARIANT *out) { return give_object(out, NULL); }
static HRESULT ignore(object *self, VARIANT *value) { return S_OK; }

static HRESULT get_id(object *self, VARIANT *out)
{
	WCHAR text[32];
	wsprintfW(text, L"ms__id%lu", InterlockedIncrement((LONG *)&of(self)->ids));
	return give_text(out, text);
}

static HRESULT get_base(object *self, VARIANT *out) { return give_text(out, of(self)->base_address ? of(self)->base_address : L""); }

static HRESULT put_base(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	release_memory(of(self)->base_address);
	of(self)->base_address = *text ? copy_text(text) : NULL;
	SysFreeString(text);
	page_changed(of(self));
	return S_OK;
}

/* The colours of the page are those of its body. */
#define BODY_COLOR(name, attribute) \
	static HRESULT get_##name(object *self, VARIANT *out) \
	{ \
		const node *const body = body_of(of(self)); \
		return give_text(out, body && attribute_of(body, attribute) ? attribute_of(body, attribute) : L""); \
	} \
	static HRESULT put_##name(object *self, VARIANT *value) \
	{ \
		node *const body = body_of(of(self)); \
		const BSTR text = text_of(value); \
		if (body) \
			set_attribute(body, attribute, text); \
		SysFreeString(text); \
		return S_OK; \
	}

BODY_COLOR(background, L"bgcolor")
BODY_COLOR(foreground, L"text")
BODY_COLOR(link_color, L"link")
BODY_COLOR(active_color, L"alink")
BODY_COLOR(visited_color, L"vlink")
BODY_COLOR(direction, L"dir")

/* ---- what it does ---- */

static HRESULT take_focus(object *self, VARIANT *args, int count, VARIANT *out)
{
	return object_call(&of(self)->view->base, MEMBER_focus, args, count, out);
}

static HRESULT has_focus(object *self, VARIANT *args, int count, VARIANT *out)
{
	const HWND focus = GetFocus();
	return give_flag(out, of(self)->window && (focus == of(self)->window || IsChild(of(self)->window, focus)));
}

static HRESULT let_go(object *self, VARIANT *args, int count, VARIANT *out)
{
	ReleaseCapture();
	return S_OK;
}

static HRESULT lay_out(object *self, VARIANT *args, int count, VARIANT *out)
{
	of(self)->stale = TRUE;
	update_layout(of(self));
	return S_OK;
}

static HRESULT word(object *self, VARIANT *args, int count, VARIANT *out) { return give_text(out, L"[object]"); }

/* Commands on the text the user edits: a page that is only read knows few. */
static const WCHAR *const known_commands[] = {L"Copy", L"Print", L"Refresh", L"SelectAll", L"Stop"};

static BOOL knows_command(const VARIANT *args, int count)
{
	const BSTR name = count ? text_of(args) : NULL;
	int index = 0;
	while (name && index < ARRAYSIZE(known_commands) && lstrcmpiW(name, known_commands[index]))
		++index;
	SysFreeString(name);
	return name && index < ARRAYSIZE(known_commands);
}

static HRESULT command_known(object *self, VARIANT *args, int count, VARIANT *out) { return give_flag(out, knows_command(args, count)); }
static HRESULT command_state(object *self, VARIANT *args, int count, VARIANT *out) { return give_flag(out, FALSE); }
static HRESULT command_text(object *self, VARIANT *args, int count, VARIANT *out) { return give_text(out, L""); }

static HRESULT do_command(object *self, VARIANT *args, int count, VARIANT *out)
{
	document *const page = of(self);
	const BSTR name = count ? text_of(args) : NULL;
	const node *const field = page->active;
	VARIANT ignored;
	BOOL done = knows_command(args, count);
	VariantInit(&ignored);
	if (!done) {
		/* A field that is typed into edits its own text. */
		const UINT message = !name ? 0 : !lstrcmpiW(name, L"Cut") ? WM_CUT : !lstrcmpiW(name, L"Paste") && is_trusted(page) ? WM_PASTE :
			!lstrcmpiW(name, L"Delete") ? WM_CLEAR : !lstrcmpiW(name, L"Undo") ? WM_UNDO : 0;
		if (message && field && field->control) {
			SendMessageW(field->control, message, 0, 0);
			done = TRUE;
		}
	} else if (!lstrcmpiW(name, L"Copy")) {
		if (field && field->control)
			SendMessageW(field->control, WM_COPY, 0, 0);
		else
			copy_selection(page);
	} else if (!lstrcmpiW(name, L"SelectAll")) {
		if (field && field->control)
			SendMessageW(field->control, EM_SETSEL, 0, -1);
		else
			select_page(page);
	} else if (!lstrcmpiW(name, L"Print")) {
		object_call(&page->view->base, MEMBER_print, NULL, 0, &ignored);
	} else if (!lstrcmpiW(name, L"Refresh")) {
		load_address(page, address_of(self), NULL);
	}
	SysFreeString(name);
	return give_flag(out, done);
}

/* ---- what this browser can do, as an object ---- */

typedef struct {
	object base;
} abilities;

static HRESULT has_feature(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = count ? text_of(args) : NULL, version = is_missing(args, count, 1) ? NULL : text_of(args + 1);
	const BOOL known = name && !lstrcmpiW(name, L"HTML") && (!version || !*version || !lstrcmpW(version, L"1.0"));
	SysFreeString(name);
	SysFreeString(version);
	return give_flag(out, known);
}

static const member ability_members[] = {{L"hasFeature", .call = has_feature}, {0}};
static const face *const ability_faces[] = {&face_IHTMLDOMImplementation, NULL};
static const member *const ability_tables[] = {ability_members, NULL};
static class_info ability_class = {ability_faces, ability_tables};

static HRESULT get_abilities(object *self, VARIANT *out)
{
	object *const made = object_create(&ability_class, sizeof(abilities));
	return made ? give_object(out, made) : E_OUTOFMEMORY;
}

/* ---- the class ---- */

static const member document_members[] = {
	{L"all", get_all}, {L"images", get_images}, {L"links", get_links}, {L"forms", get_forms}, {L"anchors", get_anchors}, {L"applets", get_applets},
	{L"scripts", get_scripts}, {L"embeds", get_embeds}, {L"plugins", get_plugins}, {L"frames", get_frames}, {L"styleSheets", get_sheets},
	{L"body", get_body}, {L"head", get_head}, {L"documentElement", get_root}, {L"activeElement", get_active}, {L"doctype", get_doctype},
	{L"title", get_title, put_title}, {L"readyState", get_state}, {L"URL", get_address, put_address}, {L"URLUnencoded", get_address},
	{L"location", get_place, put_address}, {L"parentWindow", get_window}, {L"defaultView", get_window}, {L"Script", get_window},
	{L"selection", get_selection}, {L"getSelection", .call = call_selection}, {L"referrer", get_referrer}, {L"protocol", get_protocol},
	{L"nameProp", get_name_part}, {L"lastModified", get_modified}, {L"fileModifiedDate", get_modified}, {L"fileCreatedDate", get_modified},
	{L"fileUpdatedDate", get_modified}, {L"fileSize", get_size}, {L"mimeType", get_mime}, {L"security", get_referrer},
	{L"domain", get_domain, put_domain}, {L"cookie", get_cookie, put_cookie}, {L"charset", get_charset, put_charset},
	{L"characterSet", get_charset}, {L"inputEncoding", get_charset}, {L"defaultCharset", get_charset, ignore},
	{L"designMode", get_design, put_design}, {L"compatMode", get_mode}, {L"documentMode", get_mode_number}, {L"expando", get_true, ignore},
	{L"enableDownload", get_true, ignore}, {L"inheritStyleSheets", get_false, ignore}, {L"parentDocument", get_null}, {L"namespaces", get_null},
	{L"media", get_referrer, ignore}, {L"uniqueID", get_id}, {L"baseUrl", get_base, put_base}, {L"bgColor", get_background, put_background},
	{L"fgColor", get_foreground, put_foreground}, {L"linkColor", get_link_color, put_link_color}, {L"alinkColor", get_active_color, put_active_color},
	{L"vlinkColor", get_visited_color, put_visited_color}, {L"dir", get_direction, put_direction}, {L"implementation", get_abilities},
	{L"getElementById", .call = by_id}, {L"getElementsByName", .call = by_name}, {L"getElementsByTagName", .call = by_tag},
	{L"getElementsByClassName", .call = by_class}, {L"querySelector", .call = select_one}, {L"querySelectorAll", .call = select_all},
	{L"elementFromPoint", .call = at_point}, {L"createElement", .call = make_element}, {L"createTextNode", .call = make_text},
	{L"createComment", .call = make_comment}, {L"createDocumentFragment", .call = make_fragment}, {L"createAttribute", .call = make_attribute},
	{L"importNode", .call = import_node}, {L"createStyleSheet", .call = make_sheet}, {L"createEventObject", .call = make_event},
	{L"fireEvent", .call = send_event}, {L"write", .call = do_write}, {L"writeln", .call = do_writeln}, {L"open", .call = do_open},
	{L"close", .call = do_close}, {L"clear", .call = do_clear}, {L"focus", .call = take_focus}, {L"hasFocus", .call = has_focus},
	{L"releaseCapture", .call = let_go}, {L"recalc", .call = lay_out}, {L"updateSettings", .call = do_clear}, {L"toString", .call = word},
	{L"queryCommandSupported", .call = command_known}, {L"queryCommandEnabled", .call = command_known}, {L"queryCommandState", .call = command_state},
	{L"queryCommandIndeterm", .call = command_state}, {L"queryCommandText", .call = command_text}, {L"queryCommandValue", .call = command_state},
	{L"execCommand", .call = do_command}, {0}};

static const face *const document_faces[] = {&face_IHTMLDocument2, &face_IHTMLDocument, &face_IHTMLDocument3, &face_IHTMLDocument4, &face_IHTMLDocument5,
	&face_IHTMLDocument6, &face_IHTMLDocument7, &face_IHTMLDOMNode, &face_IHTMLDOMNode2, &face_IDocumentSelector, &face_ole_object, &face_ole_document,
	&face_ole_document_view, &face_ole_window, &face_ole_in_place, &face_ole_active, &face_command_target, &face_persist_moniker, &face_persist_file,
	&face_persist_stream, &face_view_object, &face_ole_control, &face_object_safety, &face_service_provider, &face_ole_container, &face_object_site,
	&face_custom_doc, NULL};
static const member *const document_tables[] = {document_members, node_members, NULL};
static const IID *const document_events[] = {&DIID_HTMLDocumentEvents2, &DIID_HTMLDocumentEvents, NULL};

/* document.name is the form, picture, object or frame of that name. */
static BOOL find_named(object *self, const WCHAR *name, VARIANT *out)
{
	static const WCHAR *const tags[] = {L"form", L"img", L"object", L"embed", L"applet", L"iframe"};
	node *one;
	int index;
	settle(of(self));
	for (one = &of(self)->base; one; one = node_after(one, &of(self)->base))
		if (match_named(one, name))
			for (index = 0; index < ARRAYSIZE(tags); ++index)
				if (is_tag(one, tags[index]))
					return SUCCEEDED(index == 5 && one->content ? give_shared(out, &one->content->view->base) : give_node(out, one));
	return FALSE;
}

static void catch_up(object *self, int index)
{
	if (of(self)->unparsed && index != MEMBER_write && index != MEMBER_writeln && index != MEMBER_open && index != MEMBER_close && index != MEMBER_clear &&
		index != MEMBER_readyState)
		settle(of(self));
}

static void destroy_document(object *self)
{
	document *const page = of(self);
	page->closing = TRUE;
	hide_view(page);
	close_ole(page);
	close_scripts(page);
	close_timers(page->view);
	drop_listeners(&page->view->base);
	node_release_tree(&page->base);
	html_free(page->layout);
	close_pictures(page);
	if (page->messages) {
		SetWindowLongPtrW(page->messages, GWLP_USERDATA, 0);
		DestroyWindow(page->messages);
	}
	/* A program may still hold the window. */
	page->view->page = nowhere();
	object_drop(&page->view->base);
	release_memory(page->numbered);
	release_memory(page->written.text);
	release_memory(page->address);
	release_memory(page->base_address);
	release_memory(page->charset);
	release_memory(page->title);
	release_memory(page->domain);
	release_memory(page->cookie);
	release_memory(page->before);
}

class_info document_class = {document_faces, document_tables, destroy_document, find_named, NULL, document_events, TRUE, .prepare = catch_up};

document *document_create(document *outer, node *frame)
{
	document *const made = object_create(&document_class, sizeof *made);
	if (!made)
		return NULL;
	made->base.page = made;
	made->base.type = NODE_DOCUMENT;
	made->base.number = -1;
	made->stale = made->quirks = TRUE;
	made->address = copy_text(L"about:blank");
	made->outer = outer;
	made->frame = frame;
	if (!(made->view = window_create(made))) {
		release_memory(made);
		return NULL;
	}
	/* A frame has an empty page at once, which the page around it may write into. */
	if (outer) {
		parse_into(&made->base, NULL, L"<html><head></head><body></body></html>", TRUE);
		made->ready = 4;
	}
	return made;
}

HRESULT create_document(IUnknown *outer, REFIID riid, void **out)
{
	document *const made = outer ? NULL : document_create(NULL, NULL);
	HRESULT status;
	*out = NULL;
	if (!made)
		return outer ? CLASS_E_NOAGGREGATION : E_OUTOFMEMORY;
	status = object_query(&made->base.base, riid, out);
	object_drop(&made->base.base);
	return status;
}
