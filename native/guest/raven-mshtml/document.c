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
