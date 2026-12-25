/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: what nodes and elements have, and the tags of the language with their classes. */
#include "page.h"

static node *of(object *self) { return (node *)self; }

static BSTR text_argument(const VARIANT *args, int count, int index)
{
	return index < count ? text_of(args + index) : SysAllocString(L"");
}

/* ---- properties that are attributes ---- */

HRESULT reflect_get(node *self, const member *how, VARIANT *out)
{
	const WCHAR *const value = attribute_of(self, how->attribute);
	switch (how->kind) {
	case AS_FLAG:
		return give_flag(out, value != NULL);
	case AS_NUMBER:
		return give_number(out, value && (StrChrW(L"+-0123456789", *value) && *value) ? StrToIntW(value) : how->otherwise);
	case AS_VALUE:
		if (value && *value && !value[StrSpnW(value, L"0123456789")])
			return give_number(out, StrToIntW(value));
		return give_text(out, value ? value : L"");
	case AS_ADDRESS: {
		WCHAR *const whole = value ? join_address(self->page, value) : NULL;
		const HRESULT status = give_text(out, whole ? whole : L"");
		release_memory(whole);
		return status;
	}
	default:
		return give_text(out, value ? value : L"");
	}
}

HRESULT reflect_put(node *self, const member *how, VARIANT *value)
{
	if (how->kind == AS_FLAG) {
		if (flag_of(value))
			set_attribute(self, how->attribute, how->attribute);
		else
			drop_attribute(self, how->attribute);
	} else {
		const BSTR text = text_of(value);
		set_attribute(self, how->attribute, text);
		SysFreeString(text);
	}
	return S_OK;
}

/* ---- nodes ---- */

HRESULT give_node(VARIANT *out, node *one) { return give_shared(out, one ? &one->base : NULL); }

node *node_of(const VARIANT *value)
{
	object *const one = value->vt == VT_UNKNOWN || value->vt == VT_DISPATCH ? object_from(value->punkVal) : NULL;
	const class_info *const kind = one ? one->kind : NULL;
	return kind && kind->members[0] && (kind->members[0] == node_members || kind->members[1] == node_members) ? (node *)one : NULL;
}

static HRESULT node_type(object *self, VARIANT *out) { return give_number(out, of(self)->type); }

static HRESULT node_name(object *self, VARIANT *out)
{
	node *const one = of(self);
	HRESULT status;
	switch (one->type) {
	case NODE_TEXT: return give_text(out, L"#text");
	case NODE_COMMENT: return give_text(out, L"#comment");
	case NODE_DOCUMENT: return give_text(out, L"#document");
	case NODE_DOCUMENT_FRAGMENT: return give_text(out, L"#document-fragment");
	default: break;
	}
	status = give_text(out, one->text);
	if (SUCCEEDED(status) && one->type == NODE_ELEMENT)
		CharUpperW(out->bstrVal);
	return status;
}

static HRESULT node_value(object *self, VARIANT *out)
{
	const node *const one = of(self);
	out->vt = VT_NULL;
	return one->type == NODE_TEXT || one->type == NODE_COMMENT ? give_text(out, one->text) : S_OK;
}

static void set_node_text(node *one, const WCHAR *text)
{
	WCHAR *const own = copy_text(text);
	if (!own)
		return;
	release_memory(one->text);
	one->text = own;
	page_changed(one->page);
}

static HRESULT put_node_value(object *self, VARIANT *value)
{
	if (of(self)->type == NODE_TEXT || of(self)->type == NODE_COMMENT) {
		const BSTR text = text_of(value);
		set_node_text(of(self), text);
		SysFreeString(text);
	}
	return S_OK;
}

static HRESULT node_parent(object *self, VARIANT *out) { return give_node(out, of(self)->parent); }
static HRESULT node_first(object *self, VARIANT *out) { return give_node(out, of(self)->first); }
static HRESULT node_last(object *self, VARIANT *out) { return give_node(out, of(self)->last); }
static HRESULT node_next(object *self, VARIANT *out) { return give_node(out, of(self)->next); }
static HRESULT node_previous(object *self, VARIANT *out) { return give_node(out, of(self)->previous); }
static HRESULT node_children(object *self, VARIANT *out) { return give_children(out, of(self)); }
static HRESULT node_document(object *self, VARIANT *out) { return give_node(out, &of(self)->page->base); }
static HRESULT node_has_children(object *self, VARIANT *args, int count, VARIANT *out) { return give_flag(out, of(self)->first != NULL); }

static HRESULT node_attributes(object *self, VARIANT *out)
{
	return of(self)->type == NODE_ELEMENT ? give_attributes(out, of(self)) : give_object(out, NULL);
}

/* A node cannot go into itself or into what holds no nodes. */
static BOOL may_hold(const node *parent, const node *child)
{
	return child && parent->type != NODE_TEXT && parent->type != NODE_COMMENT && !node_within(parent, child) && child->type != NODE_DOCUMENT;
}

static BOOL in_page(const node *one) { return node_within(one, &one->page->base); }

static HRESULT insert_and_run(node *parent, node *child, node *before)
{
	node *const last = parent->last;
	node *one;
	const BOOL several = child->type == NODE_DOCUMENT_FRAGMENT;
	object_add(&child->base);
	node_insert(parent, child, before);
	if (in_page(parent)) {
		if (!several)
			run_scripts(parent->page, child);
		else
			for (one = before ? parent->first : last ? last->next : parent->first; one && one != before; one = one->next)
				run_scripts(parent->page, one);
	}
	object_drop(&child->base);
	return S_OK;
}

static HRESULT node_append(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const child = count ? node_of(args) : NULL;
	if (!may_hold(of(self), child))
		return E_INVALIDARG;
	give_node(out, child);
	return insert_and_run(of(self), child, NULL);
}

static HRESULT node_insert_before(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const child = count ? node_of(args) : NULL, *const before = count > 1 ? node_of(args + 1) : NULL;
	if (!may_hold(of(self), child) || (before && before->parent != of(self)))
		return E_INVALIDARG;
	give_node(out, child);
	return child == before ? S_OK : insert_and_run(of(self), child, before);
}

static HRESULT node_remove_child(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const child = count ? node_of(args) : NULL;
	if (!child || child->parent != of(self))
		return E_INVALIDARG;
	give_node(out, child);
	node_remove(child);
	return S_OK;
}

static HRESULT node_replace_child(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const child = count ? node_of(args) : NULL, *const old = count > 1 ? node_of(args + 1) : NULL;
	node *after;
	if (!may_hold(of(self), child) || !old || old->parent != of(self))
		return E_INVALIDARG;
	give_node(out, old);
	if (child == old)
		return S_OK;
	after = old->next == child ? child->next : old->next;
	node_remove(old);
	return insert_and_run(of(self), child, after);
}

static HRESULT node_clone(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const made = of(self)->type == NODE_DOCUMENT ? NULL : node_copy(of(self), count && flag_of(args));
	return made ? give_object(out, &made->base) : E_NOTIMPL;
}

/* Takes a node out of its place; without its children they stay where it was. */
static HRESULT node_remove_node(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const one = of(self), *child;
	give_node(out, one);
	if (!one->parent)
		return S_OK;
	while (!(count && flag_of(args)) && (child = one->first))
		node_insert(one->parent, child, one);
	node_remove(one);
	return S_OK;
}

static HRESULT node_replace_node(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const one = of(self), *const made = count ? node_of(args) : NULL;
	node *const parent = one->parent;
	if (!parent || !may_hold(parent, made) || made == one)
		return E_INVALIDARG;
	give_node(out, one);
	insert_and_run(parent, made, one);
	node_remove(one);
	return S_OK;
}

static HRESULT node_swap(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const one = of(self), *const other = count ? node_of(args) : NULL;
	node *const parent = one->parent, *const after = one->next;
	if (!parent || !other || !other->parent || !may_hold(parent, other) || !may_hold(other->parent, one))
		return E_INVALIDARG;
	give_node(out, one);
	if (after == other)
		node_insert(parent, other, one);
	else {
		node_insert(other->parent, one, other);
		node_insert(parent, other, after);
	}
	return S_OK;
}

static HRESULT node_contains(object *self, VARIANT *args, int count, VARIANT *out)
{
	const node *const one = count ? node_of(args) : NULL;
	return give_flag(out, one && node_within(one, of(self)));
}

static void gather_text(const node *top, builder *into)
{
	const node *one;
	if (top->type == NODE_TEXT || top->type == NODE_COMMENT) {
		add_text(into, top->text);
		return;
	}
	for (one = top->first; one; one = one->next)
		if (one->type != NODE_COMMENT)
			gather_text(one, into);
}

static HRESULT text_content(object *self, VARIANT *out)
{
	builder text = {0};
	gather_text(of(self), &text);
	out->vt = VT_BSTR;
	out->bstrVal = take_string(&text);
	return S_OK;
}

static void empty_node(node *one)
{
	while (one->first)
		node_remove(one->first);
}

static HRESULT put_text_content(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	node *made;
	if (of(self)->type == NODE_TEXT || of(self)->type == NODE_COMMENT) {
		set_node_text(of(self), text);
	} else {
		empty_node(of(self));
		if (*text && (made = node_create(of(self)->page, NODE_TEXT, text))) {
			node_insert(of(self), made, NULL);
			object_drop(&made->base);
		}
	}
	SysFreeString(text);
	return S_OK;
}

static HRESULT node_normalize(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const top = of(self), *one = top;
	while (one) {
		if (one->type == NODE_TEXT && one->next && one->next->type == NODE_TEXT) {
			builder text = {0};
			add_text(&text, one->text);
			add_text(&text, one->next->text);
			set_node_text(one, text.text ? text.text : L"");
			release_memory(text.text);
			node_remove(one->next);
		} else {
			one = node_after(one, top);
		}
	}
	return S_OK;
}

const member node_members[] = {
	{L"nodeType", node_type},
	{L"nodeName", node_name},
	{L"nodeValue", node_value, put_node_value},
	{L"parentNode", node_parent},
	{L"firstChild", node_first},
	{L"lastChild", node_last},
	{L"nextSibling", node_next},
	{L"previousSibling", node_previous},
	{L"childNodes", node_children},
	{L"attributes", node_attributes},
	{L"ownerDocument", node_document},
	{L"hasChildNodes", .call = node_has_children},
	{L"appendChild", .call = node_append},
	{L"insertBefore", .call = node_insert_before},
	{L"removeChild", .call = node_remove_child},
	{L"replaceChild", .call = node_replace_child},
	{L"cloneNode", .call = node_clone},
	{L"removeNode", .call = node_remove_node},
	{L"replaceNode", .call = node_replace_node},
	{L"swapNode", .call = node_swap},
	{L"contains", .call = node_contains},
	{L"textContent", text_content, put_text_content},
	{L"normalize", .call = node_normalize},
	{L"attachEvent", .call = attach_event},
	{L"detachEvent", .call = detach_event},
	{L"addEventListener", .call = attach_event},
	{L"removeEventListener", .call = detach_event},
	{0}};

/* ---- texts and comments ---- */

static HRESULT data_length(object *self, VARIANT *out) { return give_number(out, lstrlenW(of(self)->text)); }

static HRESULT data_text(object *self, VARIANT *out) { return give_text(out, of(self)->text); }

/* Puts text in place of a part of the node's own. */
static HRESULT splice(node *one, int from, int length, const WCHAR *text)
{
	const int whole = lstrlenW(one->text);
	builder made = {0};
	if (from < 0 || from > whole || length < 0)
		return E_INVALIDARG;
	if (length > whole - from)
		length = whole - from;
	add_part(&made, one->text, from);
	add_text(&made, text);
	add_text(&made, one->text + from + length);
	set_node_text(one, made.text ? made.text : L"");
	release_memory(made.text);
	return S_OK;
}

static HRESULT data_edit(object *self, int from, int length, const VARIANT *value)
{
	const BSTR text = value ? text_of(value) : NULL;
	const HRESULT status = splice(of(self), from, length, text);
	SysFreeString(text);
	return status;
}

static HRESULT data_append(object *self, VARIANT *args, int count, VARIANT *out)
{
	return data_edit(self, lstrlenW(of(self)->text), 0, count ? args : NULL);
}

static HRESULT data_insert(object *self, VARIANT *args, int count, VARIANT *out)
{
	return count < 2 ? DISP_E_BADPARAMCOUNT : data_edit(self, number_of(args, 0), 0, args + 1);
}

static HRESULT data_delete(object *self, VARIANT *args, int count, VARIANT *out)
{
	return count < 2 ? DISP_E_BADPARAMCOUNT : data_edit(self, number_of(args, 0), number_of(args + 1, 0), NULL);
}

static HRESULT data_replace(object *self, VARIANT *args, int count, VARIANT *out)
{
	return count < 3 ? DISP_E_BADPARAMCOUNT : data_edit(self, number_of(args, 0), number_of(args + 1, 0), args + 2);
}

static HRESULT data_substring(object *self, VARIANT *args, int count, VARIANT *out)
{
	const int whole = lstrlenW(of(self)->text), from = count ? number_of(args, 0) : 0, length = count > 1 ? number_of(args + 1, whole) : whole;
	if (from < 0 || from > whole || length < 0)
		return E_INVALIDARG;
	out->vt = VT_BSTR;
	out->bstrVal = SysAllocStringLen(of(self)->text + from, length < whole - from ? length : whole - from);
	return S_OK;
}

static HRESULT text_split(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const one = of(self);
	const int whole = lstrlenW(one->text), from = count ? number_of(args, 0) : 0;
	node *made;
	if (from < 0 || from > whole)
		return E_INVALIDARG;
	if (!(made = node_create(one->page, NODE_TEXT, one->text + from)))
		return E_OUTOFMEMORY;
	splice(one, from, whole, NULL);
	if (one->parent)
		node_insert(one->parent, made, one->next);
	return give_object(out, &made->base);
}

static HRESULT comment_markup(object *self, VARIANT *out)
{
	builder text = {0};
	write_markup(of(self), TRUE, &text);
	out->vt = VT_BSTR;
	out->bstrVal = take_string(&text);
	return S_OK;
}

static HRESULT data_to_string(object *self, VARIANT *args, int count, VARIANT *out) { return give_text(out, of(self)->text); }

static const member data_members[] = {
	{L"data", data_text, put_node_value},
	{L"length", data_length},
	{L"appendData", .call = data_append},
	{L"insertData", .call = data_insert},
	{L"deleteData", .call = data_delete},
	{L"replaceData", .call = data_replace},
	{L"substringData", .call = data_substring},
	{L"toString", .call = data_to_string},
	{0}};

static const member text_members[] = {{L"splitText", .call = text_split}, {0}};

static const face *const text_faces[] = {&face_IHTMLDOMNode, &face_IHTMLDOMTextNode, &face_IHTMLDOMTextNode2, &face_IHTMLDOMNode2, NULL};
static const member *const text_tables[] = {node_members, data_members, text_members, NULL};
class_info text_class = {text_faces, text_tables, destroy_node};

static const face *const fragment_faces[] = {&face_IHTMLDOMNode, &face_IHTMLDOMNode2, NULL};
static const member *const fragment_tables[] = {node_members, NULL};
class_info fragment_class = {fragment_faces, fragment_tables, destroy_node};

/* ---- elements ---- */

static HRESULT tag_name(object *self, VARIANT *out) { return node_name(self, out); }

static HRESULT parent_element(object *self, VARIANT *out)
{
	node *const parent = of(self)->parent;
	return give_node(out, parent && parent->type == NODE_ELEMENT ? parent : NULL);
}

static HRESULT element_style(object *self, VARIANT *out) { return give_style(out, of(self)); }

static HRESULT put_element_style(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	set_attribute(of(self), L"style", text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT element_current_style(object *self, VARIANT *out) { return give_current_style(out, of(self)); }

static BOOL is_element(const node *one, const WCHAR *what) { return one->type == NODE_ELEMENT; }

static HRESULT element_children(object *self, VARIANT *out) { return give_matches(out, of(self), is_element, NULL, FALSE); }
static HRESULT element_all(object *self, VARIANT *out) { return give_matches(out, of(self), match_all, NULL, TRUE); }

static HRESULT source_index(object *self, VARIANT *out)
{
	const node *one;
	int index = 0;
	if (!in_page(of(self)))
		return give_number(out, -1);
	for (one = &of(self)->page->base; one && one != of(self); one = node_after((node *)one, &of(self)->page->base))
		index += one->type == NODE_ELEMENT;
	return give_number(out, index);
}

static HRESULT inner_markup(object *self, VARIANT *out)
{
	builder text = {0};
	write_markup(of(self), FALSE, &text);
	out->vt = VT_BSTR;
	out->bstrVal = take_string(&text);
	return S_OK;
}

static HRESULT outer_markup(object *self, VARIANT *out) { return comment_markup(self, out); }

static HRESULT inner_text(object *self, VARIANT *out)
{
	builder text = {0};
	const node *const one = of(self);
	if (one->tag->flags & TAG_RAW)
		gather_text(one, &text);
	else
		write_text(one, &text);
	out->vt = VT_BSTR;
	out->bstrVal = take_string(&text);
	return S_OK;
}

/* Scripts that come with markup set by a program do not run. */
static void add_quietly(node *parent, node *before, const WCHAR *markup)
{
	node *one = before ? before->previous : parent->last, *inner;
	parse_into(parent, before, markup, FALSE);
	for (one = one ? one->next : parent->first; one && one != before; one = one->next)
		for (inner = one; inner; inner = node_after(inner, one))
			if (is_tag(inner, L"script"))
				inner->ready = TRUE;
}

static HRESULT put_inner_markup(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	if (of(self)->tag->flags & TAG_VOID) {
		SysFreeString(text);
		return E_FAIL;
	}
	empty_node(of(self));
	if (of(self)->tag->flags & TAG_RAW)
		put_text_content(self, value);
	else
		add_quietly(of(self), NULL, text);
	SysFreeString(text);
	return S_OK;
}

/* Text as a program gives it: its line breaks become breaks of the page. */
static void add_lines(node *parent, node *before, const WCHAR *text)
{
	while (*text) {
		const int length = StrCSpnW(text, L"\r\n");
		WCHAR *const part = copy_part(text, length);
		node *made = part && length ? node_create(parent->page, NODE_TEXT, part) : NULL;
		release_memory(part);
		if (made) {
			node_insert(parent, made, before);
			object_drop(&made->base);
		}
		text += length;
		if (!*text)
			break;
		text += text[0] == '\r' && text[1] == '\n' ? 2 : 1;
		if ((made = node_create(parent->page, NODE_ELEMENT, L"br"))) {
			node_insert(parent, made, before);
			object_drop(&made->base);
		}
	}
}

static HRESULT put_inner_text(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	if (of(self)->tag->flags & TAG_VOID) {
		SysFreeString(text);
		return E_FAIL;
	}
	if (of(self)->tag->flags & TAG_RAW) {
		put_text_content(self, value);
	} else {
		empty_node(of(self));
		add_lines(of(self), NULL, text);
	}
	SysFreeString(text);
	return S_OK;
}

static HRESULT put_outer(object *self, VARIANT *value, BOOL markup)
{
	node *const one = of(self), *const parent = one->parent;
	BSTR text;
	if (!parent)
		return E_FAIL;
	text = text_of(value);
	if (markup)
		add_quietly(parent, one, text);
	else
		add_lines(parent, one, text);
	node_remove(one);
	SysFreeString(text);
	return S_OK;
}

static HRESULT put_outer_markup(object *self, VARIANT *value) { return put_outer(self, value, TRUE); }
static HRESULT put_outer_text(object *self, VARIANT *value) { return put_outer(self, value, FALSE); }

static BOOL adjacent(node *one, const WCHAR *where, node **parent, node **before)
{
	const BOOL outside = !lstrcmpiW(where, L"beforeBegin") || !lstrcmpiW(where, L"afterEnd");
	*parent = outside ? one->parent : one;
	*before = !lstrcmpiW(where, L"beforeBegin") ? one : !lstrcmpiW(where, L"afterBegin") ? one->first : outside ? one->next : NULL;
	return *parent && (outside || !lstrcmpiW(where, L"afterBegin") || !lstrcmpiW(where, L"beforeEnd"));
}

static HRESULT insert_adjacent(object *self, VARIANT *args, int count, VARIANT *out, int what)
{
	node *parent, *before;
	BSTR where, text;
	HRESULT status = E_INVALIDARG;
	if (count < 2)
		return DISP_E_BADPARAMCOUNT;
	where = text_of(args);
	if (adjacent(of(self), where, &parent, &before)) {
		status = S_OK;
		if (what == 2) {
			node *const child = node_of(args + 1);
			if (may_hold(parent, child)) {
				give_node(out, child);
				insert_and_run(parent, child, before);
			} else {
				status = E_INVALIDARG;
			}
		} else {
			text = text_of(args + 1);
			if (what)
				add_lines(parent, before, text);
			else
				add_quietly(parent, before, text);
			SysFreeString(text);
		}
	}
	SysFreeString(where);
	return status;
}

static HRESULT insert_markup(object *self, VARIANT *args, int count, VARIANT *out) { return insert_adjacent(self, args, count, out, 0); }
static HRESULT insert_text(object *self, VARIANT *args, int count, VARIANT *out) { return insert_adjacent(self, args, count, out, 1); }
static HRESULT insert_element(object *self, VARIANT *args, int count, VARIANT *out) { return insert_adjacent(self, args, count, out, 2); }

/* ---- attributes by name ---- */

static HRESULT get_attribute(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const one = of(self);
	const BSTR name = text_argument(args, count, 0);
	const WCHAR *const value = attribute_of(one, lstrcmpiW(name, L"className") ? name : L"class");
	const int flags = count > 1 ? number_of(args + 1, 0) : 0;
	HRESULT status = S_OK;
	out->vt = VT_NULL;
	if (one->tag->flags & TAG_FIELD && !lstrcmpiW(name, L"value"))
		status = object_read_name(self, name, out);
	else if (one->tag->flags & TAG_FIELD && !lstrcmpiW(name, L"checked"))
		status = give_flag(out, field_checked(one));
	else if (value && !(flags & 2) && (!lstrcmpiW(name, L"href") || !lstrcmpiW(name, L"src")))
		status = object_read_name(self, name, out);
	else if (value)
		status = give_text(out, value);
	else
		object_own(self, name, out);
	SysFreeString(name);
	return status;
}

static HRESULT put_attribute(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const one = of(self);
	BSTR name, value;
	if (count < 2)
		return DISP_E_BADPARAMCOUNT;
	name = text_of(args);
	value = text_of(args + 1);
	if (args[1].vt == VT_DISPATCH)
		object_write_name(self, name, args + 1);
	else if (one->tag->flags & TAG_FIELD && (!lstrcmpiW(name, L"value") || !lstrcmpiW(name, L"checked")))
		object_write_name(self, name, args + 1);
	else if (args[1].vt == VT_BOOL && !args[1].boolVal)
		drop_attribute(one, name);
	else
		set_attribute(one, lstrcmpiW(name, L"className") ? name : L"class", value);
	SysFreeString(name);
	SysFreeString(value);
	return S_OK;
}

static HRESULT remove_attribute(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = text_argument(args, count, 0);
	const BOOL there = attribute_of(of(self), name) != NULL;
	drop_attribute(of(self), name);
	SysFreeString(name);
	return give_flag(out, there);
}

static HRESULT has_attribute(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = text_argument(args, count, 0);
	const BOOL there = attribute_of(of(self), name) != NULL;
	SysFreeString(name);
	return give_flag(out, there);
}

static HRESULT clear_attributes(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const one = of(self);
	int index;
	for (index = one->attribute_count - 1; index >= 0; --index)
		if (lstrcmpW(one->attributes[index].name, L"id") && lstrcmpW(one->attributes[index].name, L"name"))
			drop_attribute(one, one->attributes[index].name);
	return S_OK;
}

static HRESULT merge_attributes(object *self, VARIANT *args, int count, VARIANT *out)
{
	const node *const from = count ? node_of(args) : NULL;
	int index;
	if (!from)
		return E_INVALIDARG;
	for (index = 0; index < from->attribute_count; ++index)
		if (lstrcmpW(from->attributes[index].name, L"id") && lstrcmpW(from->attributes[index].name, L"name"))
			set_attribute(of(self), from->attributes[index].name, from->attributes[index].value);
	return S_OK;
}

static HRESULT by_tag(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = text_argument(args, count, 0);
	const HRESULT status = give_matches(out, of(self), lstrcmpW(name, L"*") ? match_tag : match_all, name, TRUE);
	SysFreeString(name);
	return status;
}

static HRESULT by_class(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = text_argument(args, count, 0);
	const HRESULT status = give_matches(out, of(self), match_class, name, TRUE);
	SysFreeString(name);
	return status;
}

static HRESULT select_one(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR what = text_argument(args, count, 0);
	node *one;
	for (one = node_after(of(self), of(self)); one; one = node_after(one, of(self)))
		if (one->type == NODE_ELEMENT && match_selector(one, what))
			break;
	SysFreeString(what);
	return give_node(out, one);
}

/* A list that stays as it is when the page changes. */
static HRESULT select_all(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR what = text_argument(args, count, 0);
	node *one, **found = NULL;
	int length = 0;
	HRESULT status;
	for (one = node_after(of(self), of(self)); one; one = node_after(one, of(self)))
		if (one->type == NODE_ELEMENT && match_selector(one, what)) {
			node **const grown = resize(found, (length + 1) * sizeof *grown);
			if (!grown)
				break;
			found = grown;
			found[length++] = one;
		}
	SysFreeString(what);
	status = give_nodes(out, found, length);
	release_memory(found);
	return status;
}

static HRESULT matches_selector(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR what = text_argument(args, count, 0);
	const BOOL found = match_selector(of(self), what);
	SysFreeString(what);
	return give_flag(out, found);
}

/* ---- where elements lie ---- */

static BOOL is_placed(node *one)
{
	char text[32];
	return update_layout(one->page) && html_computed(one->page->layout, one->number, "position", text, sizeof text) && lstrcmpA(text, "static");
}

/* The element whose corner the offsets of this one count from. */
static node *offset_parent(node *one)
{
	node *at;
	if (is_tag(one, L"body") || is_tag(one, L"html"))
		return NULL;
	for (at = one->parent; at && at->type == NODE_ELEMENT; at = at->parent)
		if (is_tag(at, L"body") || is_tag(at, L"td") || is_tag(at, L"th") || is_tag(at, L"table") || is_placed(at))
			return at;
	return NULL;
}

static HRESULT offset(object *self, VARIANT *out, int side)
{
	node *const parent = offset_parent(of(self));
	RECT box = {0}, from = {0};
	if (element_box(of(self), FALSE, &box) && side < 2 && parent && !is_tag(parent, L"body"))
		element_box(parent, FALSE, &from);
	return give_number(out, side == 0 ? box.left - from.left : side == 1 ? box.top - from.top : side == 2 ? box.right - box.left : box.bottom - box.top);
}

static HRESULT offset_left(object *self, VARIANT *out) { return offset(self, out, 0); }
static HRESULT offset_top(object *self, VARIANT *out) { return offset(self, out, 1); }
static HRESULT offset_width(object *self, VARIANT *out) { return offset(self, out, 2); }
static HRESULT offset_height(object *self, VARIANT *out) { return offset(self, out, 3); }
static HRESULT get_offset_parent(object *self, VARIANT *out) { return give_node(out, offset_parent(of(self))); }

static int border_of(node *one, const char *side)
{
	char text[32];
	return html_computed(one->page->layout, one->number, side, text, sizeof text) ? StrToIntA(text) : 0;
}

/* The element that stands for the window: its sizes are those of the view, and its scrolling is the view's. */
static BOOL is_viewport(const node *one) { return is_tag(one, one->page->quirks ? L"body" : L"html"); }

static HRESULT client(object *self, VARIANT *out, int side)
{
	node *const one = of(self);
	RECT box = {0};
	if (is_viewport(one) && side >= 2) {
		update_layout(one->page);
		return give_number(out, side == 2 ? one->page->laid_width : one->page->laid_height);
	}
	if (!element_box(one, FALSE, &box))
		return give_number(out, 0);
	switch (side) {
	case 0: return give_number(out, border_of(one, "border-left-width"));
	case 1: return give_number(out, border_of(one, "border-top-width"));
	case 2: return give_number(out, box.right - box.left - border_of(one, "border-left-width") - border_of(one, "border-right-width"));
	default: return give_number(out, box.bottom - box.top - border_of(one, "border-top-width") - border_of(one, "border-bottom-width"));
	}
}

static HRESULT client_left(object *self, VARIANT *out) { return client(self, out, 0); }
static HRESULT client_top(object *self, VARIANT *out) { return client(self, out, 1); }
static HRESULT client_width(object *self, VARIANT *out) { return client(self, out, 2); }
static HRESULT client_height(object *self, VARIANT *out) { return client(self, out, 3); }

static HRESULT scroll_width(object *self, VARIANT *out)
{
	document *const page = of(self)->page;
	if (!is_viewport(of(self)) && !is_tag(of(self), L"body"))
		return client(self, out, 2);
	update_layout(page);
	return give_number(out, page->extent.cx > page->laid_width ? page->extent.cx : page->laid_width);
}

static HRESULT scroll_height(object *self, VARIANT *out)
{
	document *const page = of(self)->page;
	if (!is_viewport(of(self)) && !is_tag(of(self), L"body"))
		return client(self, out, 3);
	update_layout(page);
	return give_number(out, page->extent.cy > page->laid_height ? page->extent.cy : page->laid_height);
}

static HRESULT scroll_left(object *self, VARIANT *out) { return give_number(out, is_viewport(of(self)) ? of(self)->page->scroll_x : 0); }
static HRESULT scroll_top(object *self, VARIANT *out) { return give_number(out, is_viewport(of(self)) ? of(self)->page->scroll_y : 0); }

static HRESULT put_scroll_left(object *self, VARIANT *value)
{
	if (is_viewport(of(self)))
		scroll_view_to(of(self)->page, number_of(value, 0), of(self)->page->scroll_y);
	return S_OK;
}

static HRESULT put_scroll_top(object *self, VARIANT *value)
{
	if (is_viewport(of(self)))
		scroll_view_to(of(self)->page, of(self)->page->scroll_x, number_of(value, 0));
	return S_OK;
}

static HRESULT scroll_here(object *self, VARIANT *args, int count, VARIANT *out)
{
	scroll_into_view(of(self), is_missing(args, count, 0) || flag_of(args));
	return S_OK;
}

typedef struct {
	object base;
	RECT box;
} rectangle;

static HRESULT box_left(object *self, VARIANT *out) { return give_number(out, ((rectangle *)self)->box.left); }
static HRESULT box_top(object *self, VARIANT *out) { return give_number(out, ((rectangle *)self)->box.top); }
static HRESULT box_right(object *self, VARIANT *out) { return give_number(out, ((rectangle *)self)->box.right); }
static HRESULT box_bottom(object *self, VARIANT *out) { return give_number(out, ((rectangle *)self)->box.bottom); }
static HRESULT box_width(object *self, VARIANT *out) { return give_number(out, ((rectangle *)self)->box.right - ((rectangle *)self)->box.left); }
static HRESULT box_height(object *self, VARIANT *out) { return give_number(out, ((rectangle *)self)->box.bottom - ((rectangle *)self)->box.top); }

static const member rectangle_members[] = {
	{L"left", box_left},
	{L"top", box_top},
	{L"right", box_right},
	{L"bottom", box_bottom},
	{L"width", box_width},
	{L"height", box_height},
	{0}};
static const face *const rectangle_faces[] = {&face_IHTMLRect, &face_IHTMLRect2, NULL};
static const member *const rectangle_tables[] = {rectangle_members, NULL};
static class_info rectangle_class = {rectangle_faces, rectangle_tables};

static HRESULT bounding_box(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const one = of(self);
	rectangle *const made = object_create(&rectangle_class, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	if (element_box(one, FALSE, &made->box))
		OffsetRect(&made->box, -one->page->scroll_x, -one->page->scroll_y);
	return give_object(out, &made->base);
}

/* ---- what elements do ---- */

static HRESULT element_click(object *self, VARIANT *args, int count, VARIANT *out)
{
	happening what = {L"click"};
	click_element(of(self), &what);
	return S_OK;
}

static HRESULT element_focus(object *self, VARIANT *args, int count, VARIANT *out)
{
	set_focus(of(self)->page, of(self));
	return S_OK;
}

static HRESULT element_blur(object *self, VARIANT *args, int count, VARIANT *out)
{
	if (of(self)->page->active == of(self))
		set_focus(of(self)->page, NULL);
	return S_OK;
}

static HRESULT element_fire(object *self, VARIANT *args, int count, VARIANT *out)
{
	const BSTR name = text_argument(args, count, 0);
	happening what = {name};
	if (!StrCmpNIW(name, L"on", 2))
		what.type = name + 2;
	give_flag(out, fire(self, &what));
	SysFreeString(name);
	return S_OK;
}

static HRESULT element_ready(object *self, VARIANT *out) { return give_text(out, L"complete"); }
static HRESULT element_disabled(object *self, VARIANT *out) { return give_flag(out, is_disabled(of(self))); }
static HRESULT holds_children(object *self, VARIANT *out) { return give_flag(out, !(of(self)->tag->flags & TAG_VOID)); }
static HRESULT is_text_edit(object *self, VARIANT *out)
{
	return give_flag(out, is_tag(of(self), L"body") || is_tag(of(self), L"input") || is_tag(of(self), L"textarea") || is_tag(of(self), L"button"));
}

static HRESULT parent_text_edit(object *self, VARIANT *out)
{
	node *at = of(self)->parent;
	while (at && !is_tag(at, L"body") && !is_tag(at, L"textarea") && !is_tag(at, L"button"))
		at = at->parent;
	return give_node(out, at);
}

static HRESULT content_editable(object *self, VARIANT *out)
{
	const WCHAR *const value = attribute_of(of(self), L"contenteditable");
	return give_text(out, value && *value ? value : value ? L"true" : L"inherit");
}

static HRESULT put_content_editable(object *self, VARIANT *value)
{
	const BSTR text = text_of(value);
	set_attribute(of(self), L"contenteditable", text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT is_editable(object *self, VARIANT *out)
{
	const node *at;
	for (at = of(self); at && at->type == NODE_ELEMENT; at = at->parent) {
		const WCHAR *const value = attribute_of(at, L"contenteditable");
		if (value && lstrcmpiW(value, L"inherit"))
			return give_flag(out, lstrcmpiW(value, L"false"));
	}
	return give_flag(out, of(self)->page->design);
}

static HRESULT nothing(object *self, VARIANT *args, int count, VARIANT *out) { return S_OK; }

static HRESULT take_pointer(object *self, VARIANT *args, int count, VARIANT *out)
{
	document *const page = of(self)->page;
	if (page->window) {
		SetCapture(page->window);
		page->pressed = of(self);
	}
	return S_OK;
}

static HRESULT let_pointer_go(object *self, VARIANT *args, int count, VARIANT *out)
{
	if (of(self)->page->window && GetCapture() == of(self)->page->window)
		ReleaseCapture();
	return S_OK;
}

static HRESULT element_to_string(object *self, VARIANT *args, int count, VARIANT *out) { return give_text(out, L"[object]"); }
static HRESULT unique_number(object *self, VARIANT *out) { return give_number(out, (LONG)((ULONG_PTR)self >> 4) & 0x7fffffff); }

static HRESULT unique_id(object *self, VARIANT *out)
{
	WCHAR text[32];
	wsprintfW(text, L"ms__id%u", (unsigned)((ULONG_PTR)self >> 4));
	return give_text(out, text);
}

static HRESULT element_range(object *self, VARIANT *args, int count, VARIANT *out) { return give_range(out, of(self)); }

const member element_members[] = {
	{L"tagName", tag_name},
	{L"id", .attribute = L"id", .kind = AS_TEXT},
	{L"className", .attribute = L"class", .kind = AS_TEXT},
	{L"title", .attribute = L"title", .kind = AS_TEXT},
	{L"lang", .attribute = L"lang", .kind = AS_TEXT},
	{L"language", .attribute = L"language", .kind = AS_TEXT},
	{L"dir", .attribute = L"dir", .kind = AS_TEXT},
	{L"accessKey", .attribute = L"accesskey", .kind = AS_TEXT},
	{L"tabIndex", .attribute = L"tabindex", .kind = AS_NUMBER},
	{L"hideFocus", .attribute = L"hidefocus", .kind = AS_FLAG},
	{L"scopeName", .attribute = L"scopename", .kind = AS_TEXT},
	{L"parentElement", parent_element},
	{L"document", node_document},
	{L"style", element_style, put_element_style},
	{L"runtimeStyle", element_style},
	{L"currentStyle", element_current_style},
	{L"children", element_children},
	{L"all", element_all},
	{L"sourceIndex", source_index},
	{L"innerHTML", inner_markup, put_inner_markup},
	{L"outerHTML", outer_markup, put_outer_markup},
	{L"innerText", inner_text, put_inner_text},
	{L"outerText", inner_text, put_outer_text},
	{L"insertAdjacentHTML", .call = insert_markup},
	{L"insertAdjacentText", .call = insert_text},
	{L"insertAdjacentElement", .call = insert_element},
	{L"getAttribute", .call = get_attribute},
	{L"setAttribute", .call = put_attribute},
	{L"removeAttribute", .call = remove_attribute},
	{L"hasAttribute", .call = has_attribute},
	{L"clearAttributes", .call = clear_attributes},
	{L"mergeAttributes", .call = merge_attributes},
	{L"getElementsByTagName", .call = by_tag},
	{L"getElementsByClassName", .call = by_class},
	{L"querySelector", .call = select_one},
	{L"querySelectorAll", .call = select_all},
	{L"msMatchesSelector", .call = matches_selector},
	{L"offsetLeft", offset_left},
	{L"offsetTop", offset_top},
	{L"offsetWidth", offset_width},
	{L"offsetHeight", offset_height},
	{L"offsetParent", get_offset_parent},
	{L"clientLeft", client_left},
	{L"clientTop", client_top},
	{L"clientWidth", client_width},
	{L"clientHeight", client_height},
	{L"scrollWidth", scroll_width},
	{L"scrollHeight", scroll_height},
	{L"scrollLeft", scroll_left, put_scroll_left},
	{L"scrollTop", scroll_top, put_scroll_top},
	{L"scrollIntoView", .call = scroll_here},
	{L"doScroll", .call = nothing},
	{L"getBoundingClientRect", .call = bounding_box},
	{L"click", .call = element_click},
	{L"focus", .call = element_focus},
	{L"setActive", .call = element_focus},
	{L"blur", .call = element_blur},
	{L"fireEvent", .call = element_fire},
	{L"setCapture", .call = take_pointer},
	{L"releaseCapture", .call = let_pointer_go},
	{L"readyState", element_ready},
	{L"disabled", .attribute = L"disabled", .kind = AS_FLAG},
	{L"isDisabled", element_disabled},
	{L"canHaveChildren", holds_children},
	{L"canHaveHTML", holds_children},
	{L"isTextEdit", is_text_edit},
	{L"parentTextEdit", parent_text_edit},
	{L"contentEditable", content_editable, put_content_editable},
	{L"isContentEditable", is_editable},
	{L"uniqueNumber", unique_number},
	{L"uniqueID", unique_id},
	{L"toString", .call = element_to_string},
	{0}};

/* An attribute the page has beyond those of the language reads as a property, and changes as one. */
static BOOL find_attribute(object *self, const WCHAR *name, VARIANT *out)
{
	const WCHAR *const value = attribute_of(of(self), name);
	if (is_tag(of(self), L"hta:application") && !lstrcmpiW(name, L"commandLine"))
		return SUCCEEDED(give_text(out, of(self)->page->command_line ? of(self)->page->command_line : L""));
	return value && StrCmpNIW(name, L"on", 2) && SUCCEEDED(give_text(out, value));
}

static BOOL find_in_form(object *self, const WCHAR *name, VARIANT *out) { return find_form_field(self, name, out) || find_attribute(self, name, out); }
static BOOL find_in_list(object *self, const WCHAR *name, VARIANT *out) { return find_option(self, name, out) || find_attribute(self, name, out); }

static HRESULT store_attribute(object *self, const WCHAR *name, VARIANT *value)
{
	BSTR text;
	if (!attribute_of(of(self), name) || value->vt == VT_DISPATCH)
		return S_FALSE;
	text = text_of(value);
	set_attribute(of(self), name, text);
	SysFreeString(text);
	return S_OK;
}

/* ---- links ---- */

static HRESULT link_part(object *self, VARIANT *out, const WCHAR *part)
{
	const WCHAR *const value = attribute_of(of(self), L"href");
	WCHAR *const whole = value ? join_address(of(self)->page, value) : NULL;
	const HRESULT status = give_address_part(out, whole ? whole : L"", part);
	release_memory(whole);
	return status;
}

static HRESULT link_protocol(object *self, VARIANT *out) { return link_part(self, out, L"protocol"); }
static HRESULT link_host(object *self, VARIANT *out) { return link_part(self, out, L"host"); }
static HRESULT link_hostname(object *self, VARIANT *out) { return link_part(self, out, L"hostname"); }
static HRESULT link_port(object *self, VARIANT *out) { return link_part(self, out, L"port"); }
static HRESULT link_path(object *self, VARIANT *out) { return link_part(self, out, L"pathname"); }
static HRESULT link_search(object *self, VARIANT *out) { return link_part(self, out, L"search"); }
static HRESULT link_hash(object *self, VARIANT *out) { return link_part(self, out, L"hash"); }

static HRESULT link_to_string(object *self, VARIANT *args, int count, VARIANT *out) { return link_part(self, out, L"href"); }

static const member link_members[] = {
	{L"href", .attribute = L"href", .kind = AS_ADDRESS},
	{L"target", .attribute = L"target", .kind = AS_TEXT},
	{L"name", .attribute = L"name", .kind = AS_TEXT},
	{L"rel", .attribute = L"rel", .kind = AS_TEXT},
	{L"rev", .attribute = L"rev", .kind = AS_TEXT},
	{L"urn", .attribute = L"urn", .kind = AS_TEXT},
	{L"Methods", .attribute = L"methods", .kind = AS_TEXT},
	{L"charset", .attribute = L"charset", .kind = AS_TEXT},
	{L"hreflang", .attribute = L"hreflang", .kind = AS_TEXT},
	{L"type", .attribute = L"type", .kind = AS_TEXT},
	{L"shape", .attribute = L"shape", .kind = AS_TEXT},
	{L"coords", .attribute = L"coords", .kind = AS_TEXT},
	{L"alt", .attribute = L"alt", .kind = AS_TEXT},
	{L"noHref", .attribute = L"nohref", .kind = AS_FLAG},
	{L"protocol", link_protocol},
	{L"host", link_host},
	{L"hostname", link_hostname},
	{L"port", link_port},
	{L"pathname", link_path},
	{L"search", link_search},
	{L"hash", link_hash},
	{L"toString", .call = link_to_string},
	{0}};

/* ---- pictures ---- */

static picture *picture_of(node *one)
{
	const WCHAR *const source = attribute_of(one, L"src");
	WCHAR *whole;
	picture *found;
	if (!source || !*source)
		return NULL;
	whole = join_address(one->page, source);
	found = whole ? find_picture(one->page, whole) : NULL;
	release_memory(whole);
	return found;
}

static HRESULT picture_side(object *self, VARIANT *out, BOOL high, BOOL natural)
{
	node *const one = of(self);
	const WCHAR *const given = natural ? NULL : attribute_of(one, high ? L"height" : L"width");
	const picture *drawn;
	RECT box;
	if (!natural && in_page(one) && element_box(one, TRUE, &box))
		return give_number(out, high ? box.bottom - box.top : box.right - box.left);
	if (given)
		return give_number(out, StrToIntW(given));
	drawn = picture_of(one);
	return give_number(out, !drawn ? 0 : high ? drawn->size.cy : drawn->size.cx);
}

static HRESULT picture_width(object *self, VARIANT *out) { return picture_side(self, out, FALSE, FALSE); }
static HRESULT picture_height(object *self, VARIANT *out) { return picture_side(self, out, TRUE, FALSE); }
static HRESULT natural_width(object *self, VARIANT *out) { return picture_side(self, out, FALSE, TRUE); }
static HRESULT natural_height(object *self, VARIANT *out) { return picture_side(self, out, TRUE, TRUE); }

static HRESULT put_side(object *self, VARIANT *value, const WCHAR *name)
{
	const BSTR text = text_of(value);
	set_attribute(of(self), name, text);
	SysFreeString(text);
	return S_OK;
}

static HRESULT put_width(object *self, VARIANT *value) { return put_side(self, value, L"width"); }
static HRESULT put_height(object *self, VARIANT *value) { return put_side(self, value, L"height"); }

/* Pictures load at once, and say so as if they had taken their time. */
static HRESULT put_picture_source(object *self, VARIANT *value)
{
	put_side(self, value, L"src");
	fire_simple(self, picture_of(of(self)) && !picture_of(of(self))->failed ? L"load" : L"error");
	return S_OK;
}

static HRESULT picture_source(object *self, VARIANT *out)
{
	static const member how = {L"src", .attribute = L"src", .kind = AS_ADDRESS};
	return reflect_get(of(self), &how, out);
}

static HRESULT picture_complete(object *self, VARIANT *out)
{
	const picture *const drawn = picture_of(of(self));
	return give_flag(out, drawn && !drawn->failed);
}

static HRESULT picture_ready(object *self, VARIANT *out)
{
	const picture *const drawn = picture_of(of(self));
	return give_text(out, drawn && !drawn->failed ? L"complete" : L"uninitialized");
}

static const member picture_members[] = {
	{L"src", picture_source, put_picture_source},
	{L"width", picture_width, put_width},
	{L"height", picture_height, put_height},
	{L"naturalWidth", natural_width},
	{L"naturalHeight", natural_height},
	{L"complete", picture_complete},
	{L"readyState", picture_ready},
	{L"alt", .attribute = L"alt", .kind = AS_TEXT},
	{L"name", .attribute = L"name", .kind = AS_TEXT},
	{L"align", .attribute = L"align", .kind = AS_TEXT},
	{L"border", .attribute = L"border", .kind = AS_VALUE},
	{L"hspace", .attribute = L"hspace", .kind = AS_NUMBER},
	{L"vspace", .attribute = L"vspace", .kind = AS_NUMBER},
	{L"useMap", .attribute = L"usemap", .kind = AS_TEXT},
	{L"isMap", .attribute = L"ismap", .kind = AS_FLAG},
	{L"lowsrc", .attribute = L"lowsrc", .kind = AS_ADDRESS},
	{L"dynsrc", .attribute = L"dynsrc", .kind = AS_ADDRESS},
	{L"longDesc", .attribute = L"longdesc", .kind = AS_TEXT},
	{0}};

/* ---- tables ---- */

static BOOL is_cell(const node *one, const WCHAR *what) { return is_tag(one, L"td") || is_tag(one, L"th"); }

static node *table_of(node *one)
{
	while (one && !is_tag(one, L"table"))
		one = one->parent;
	return one;
}

/* The rows of a table or of one of its sections: the head's first and the foot's last, without those of tables in its cells. */
static int gather_rows(node *top, node **into)
{
	static const WCHAR *const order[] = {L"thead", NULL, L"tfoot"};
	node *part, *one;
	int count = 0, pass;
	if (!is_tag(top, L"table")) {
		for (one = top->first; one; one = one->next)
			if (is_tag(one, L"tr")) {
				if (into)
					into[count] = one;
				++count;
			}
		return count;
	}
	for (pass = 0; pass < 3; ++pass)
		for (part = top->first; part; part = part->next) {
			if (pass == 1 && is_tag(part, L"tr")) {
				if (into)
					into[count] = part;
				++count;
			} else if (order[pass] ? is_tag(part, order[pass]) : is_tag(part, L"tbody")) {
				count += gather_rows(part, into ? into + count : NULL);
			}
		}
	return count;
}

static HRESULT table_rows(object *self, VARIANT *out)
{
	const int count = gather_rows(of(self), NULL);
	node **const rows = allocate((count + 1) * sizeof *rows);
	HRESULT status;
	if (!rows)
		return E_OUTOFMEMORY;
	gather_rows(of(self), rows);
	status = give_nodes(out, rows, count);
	release_memory(rows);
	return status;
}

static HRESULT table_cells(object *self, VARIANT *out) { return give_matches(out, of(self), is_cell, NULL, TRUE); }
static HRESULT row_cells(object *self, VARIANT *out) { return give_matches(out, of(self), is_cell, NULL, FALSE); }
static HRESULT table_bodies(object *self, VARIANT *out) { return give_matches(out, of(self), match_tag, L"tbody", FALSE); }

static node *child_tag(const node *one, const WCHAR *name)
{
	node *child = one->first;
	while (child && !is_tag(child, name))
		child = child->next;
	return child;
}

static HRESULT table_head(object *self, VARIANT *out) { return give_node(out, child_tag(of(self), L"thead")); }
static HRESULT table_foot(object *self, VARIANT *out) { return give_node(out, child_tag(of(self), L"tfoot")); }
static HRESULT table_caption(object *self, VARIANT *out) { return give_node(out, child_tag(of(self), L"caption")); }

static HRESULT make_section(node *table, const WCHAR *name, VARIANT *out)
{
	node *made = child_tag(table, name);
	if (made)
		return give_node(out, made);
	if (!(made = node_create(table->page, NODE_ELEMENT, name)))
		return E_OUTOFMEMORY;
	node_insert(table, made, lstrcmpW(name, L"tfoot") ? table->first : NULL);
	return give_object(out, &made->base);
}

static HRESULT drop_section(node *table, const WCHAR *name)
{
	node *const old = child_tag(table, name);
	if (old)
		node_remove(old);
	return S_OK;
}

static HRESULT make_head(object *self, VARIANT *args, int count, VARIANT *out) { return make_section(of(self), L"thead", out); }
static HRESULT make_foot(object *self, VARIANT *args, int count, VARIANT *out) { return make_section(of(self), L"tfoot", out); }
static HRESULT make_caption(object *self, VARIANT *args, int count, VARIANT *out) { return make_section(of(self), L"caption", out); }
static HRESULT drop_head(object *self, VARIANT *args, int count, VARIANT *out) { return drop_section(of(self), L"thead"); }
static HRESULT drop_foot(object *self, VARIANT *args, int count, VARIANT *out) { return drop_section(of(self), L"tfoot"); }
static HRESULT drop_caption(object *self, VARIANT *args, int count, VARIANT *out) { return drop_section(of(self), L"caption"); }

static HRESULT insert_row(object *self, VARIANT *args, int count, VARIANT *out)
{
	node *const top = of(self);
	const int length = gather_rows(top, NULL), at = is_missing(args, count, 0) ? -1 : number_of(args, -1);
	node **const rows = allocate((length + 1) * sizeof *rows), *made, *parent, *before = NULL;
	if (!rows)
		return E_OUTOFMEMORY;
	gather_rows(top, rows);
	if (at < -1 || at > length) {
		release_memory(rows);
		return E_INVALIDARG;
	}
	if (at >= 0 && at < length)
		before = rows[at];
	parent = before ? before->parent : length ? rows[length - 1]->parent : top;
	release_memory(rows);
	/* A table without rows gets a body for its first. */
	if (parent == top && is_tag(top, L"table") && !length) {
		node *body = child_tag(top, L"tbody");
		if (!body && (body = node_create(top->page, NODE_ELEMENT, L"tbody"))) {
			node_insert(top, body, NULL);
			object_drop(&body->base);
		}
		if (body)
			parent = body;
	}
	if (!(made = node_create(top->page, NODE_ELEMENT, L"tr")))
		return E_OUTOFMEMORY;
	node_insert(parent, made, before);
	return give_object(out, &made->base);
}

static HRESULT delete_row(object *self, VARIANT *args, int count, VARIANT *out)
{
	const int length = gather_rows(of(self), NULL);
	int at = is_missing(args, count, 0) ? -1 : number_of(args, -1);
	node **rows;
	if (at == -1)
		at = length - 1;
	if (at < 0 || at >= length)
		return E_INVALIDARG;
	if (!(rows = allocate(length * sizeof *rows)))
		return E_OUTOFMEMORY;
	gather_rows(of(self), rows);
	node_remove(rows[at]);
	release_memory(rows);
	return S_OK;
}

static node *cell_at(node *row, int index)
{
	node *one;
	for (one = row->first; one; one = one->next)
		if (is_cell(one, NULL) && !index--)
			return one;
	return NULL;
}

static HRESULT insert_cell(object *self, VARIANT *args, int count, VARIANT *out)
{
	const int at = is_missing(args, count, 0) ? -1 : number_of(args, -1);
	node *const made = node_create(of(self)->page, NODE_ELEMENT, L"td");
	if (!made)
		return E_OUTOFMEMORY;
	node_insert(of(self), made, at < 0 ? NULL : cell_at(of(self), at));
	return give_object(out, &made->base);
}

static HRESULT delete_cell(object *self, VARIANT *args, int count, VARIANT *out)
{
	const int at = is_missing(args, count, 0) ? -1 : number_of(args, -1);
	node *one = at < 0 ? NULL : cell_at(of(self), at);
	if (at < 0)
		for (one = of(self)->last; one && !is_cell(one, NULL); one = one->previous)
			;
	if (!one)
		return E_INVALIDARG;
	node_remove(one);
	return S_OK;
}

static HRESULT row_place(node *top, const node *row, VARIANT *out)
{
	const int count = top ? gather_rows(top, NULL) : 0;
	node **const rows = allocate((count + 1) * sizeof *rows);
	int index = 0;
	if (!rows)
		return E_OUTOFMEMORY;
	if (top)
		gather_rows(top, rows);
	while (index < count && rows[index] != row)
		++index;
	release_memory(rows);
	return give_number(out, index < count ? index : -1);
}

static HRESULT row_index(object *self, VARIANT *out) { return row_place(table_of(of(self)), of(self), out); }
static HRESULT section_row_index(object *self, VARIANT *out) { return row_place(of(self)->parent, of(self), out); }

static HRESULT cell_index(object *self, VARIANT *out)
{
	const node *one;
	int index = 0;
	if (!of(self)->parent)
		return give_number(out, -1);
	for (one = of(self)->previous; one; one = one->previous)
		index += is_cell(one, NULL);
	return give_number(out, index);
}

static const member table_members[] = {
	{L"rows", table_rows},
	{L"cells", table_cells},
	{L"tBodies", table_bodies},
	{L"tHead", table_head},
	{L"tFoot", table_foot},
	{L"caption", table_caption},
	{L"createTHead", .call = make_head},
	{L"createTFoot", .call = make_foot},
	{L"createCaption", .call = make_caption},
	{L"deleteTHead", .call = drop_head},
	{L"deleteTFoot", .call = drop_foot},
	{L"deleteCaption", .call = drop_caption},
	{L"insertRow", .call = insert_row},
	{L"deleteRow", .call = delete_row},
	{L"cols", .attribute = L"cols", .kind = AS_NUMBER},
	{L"cellPadding", .attribute = L"cellpadding", .kind = AS_VALUE},
	{L"cellSpacing", .attribute = L"cellspacing", .kind = AS_VALUE},
	{L"frame", .attribute = L"frame", .kind = AS_TEXT},
	{L"rules", .attribute = L"rules", .kind = AS_TEXT},
	{L"summary", .attribute = L"summary", .kind = AS_TEXT},
	{0}};

static const member section_members[] = {
	{L"rows", table_rows},
	{L"insertRow", .call = insert_row},
	{L"deleteRow", .call = delete_row},
	{0}};

static const member row_members[] = {
	{L"cells", row_cells},
	{L"rowIndex", row_index},
	{L"sectionRowIndex", section_row_index},
	{L"insertCell", .call = insert_cell},
	{L"deleteCell", .call = delete_cell},
	{0}};

static const member cell_members[] = {
	{L"cellIndex", cell_index},
	{L"colSpan", .attribute = L"colspan", .kind = AS_NUMBER, .otherwise = 1},
	{L"rowSpan", .attribute = L"rowspan", .kind = AS_NUMBER, .otherwise = 1},
	{L"span", .attribute = L"span", .kind = AS_NUMBER, .otherwise = 1},
	{L"abbr", .attribute = L"abbr", .kind = AS_TEXT},
	{L"axis", .attribute = L"axis", .kind = AS_TEXT},
	{L"headers", .attribute = L"headers", .kind = AS_TEXT},
	{L"scope", .attribute = L"scope", .kind = AS_TEXT},
	{0}};

/* ---- the attributes of looks that many tags share ---- */

static const member look_members[] = {
	{L"align", .attribute = L"align", .kind = AS_TEXT},
	{L"vAlign", .attribute = L"valign", .kind = AS_TEXT},
	{L"noWrap", .attribute = L"nowrap", .kind = AS_FLAG},
	{L"bgColor", .attribute = L"bgcolor", .kind = AS_TEXT},
	{L"background", .attribute = L"background", .kind = AS_ADDRESS},
	{L"border", .attribute = L"border", .kind = AS_VALUE},
	{L"borderColor", .attribute = L"bordercolor", .kind = AS_TEXT},
	{L"borderColorLight", .attribute = L"bordercolorlight", .kind = AS_TEXT},
	{L"borderColorDark", .attribute = L"bordercolordark", .kind = AS_TEXT},
	{L"width", .attribute = L"width", .kind = AS_VALUE},
	{L"height", .attribute = L"height", .kind = AS_VALUE},
	{L"color", .attribute = L"color", .kind = AS_TEXT},
	{L"face", .attribute = L"face", .kind = AS_TEXT},
	{L"size", .attribute = L"size", .kind = AS_VALUE},
	{L"noShade", .attribute = L"noshade", .kind = AS_FLAG},
	{L"clear", .attribute = L"clear", .kind = AS_TEXT},
	{L"compact", .attribute = L"compact", .kind = AS_FLAG},
	{L"start", .attribute = L"start", .kind = AS_NUMBER, .otherwise = 1},
	{L"type", .attribute = L"type", .kind = AS_TEXT},
	{L"value", .attribute = L"value", .kind = AS_VALUE},
	{L"cite", .attribute = L"cite", .kind = AS_TEXT},
	{L"dateTime", .attribute = L"datetime", .kind = AS_TEXT},
	{L"name", .attribute = L"name", .kind = AS_TEXT},
	{0}};

/* ---- the page's own elements ---- */

static const member body_members[] = {
	{L"text", .attribute = L"text", .kind = AS_TEXT},
	{L"link", .attribute = L"link", .kind = AS_TEXT},
	{L"vLink", .attribute = L"vlink", .kind = AS_TEXT},
	{L"aLink", .attribute = L"alink", .kind = AS_TEXT},
	{L"scroll", .attribute = L"scroll", .kind = AS_TEXT},
	{L"bgProperties", .attribute = L"bgproperties", .kind = AS_TEXT},
	{L"leftMargin", .attribute = L"leftmargin", .kind = AS_VALUE},
	{L"topMargin", .attribute = L"topmargin", .kind = AS_VALUE},
	{L"rightMargin", .attribute = L"rightmargin", .kind = AS_VALUE},
	{L"bottomMargin", .attribute = L"bottommargin", .kind = AS_VALUE},
	{L"createTextRange", .call = element_range},
	{0}};

static HRESULT raw_text(object *self, VARIANT *out)
{
	builder text = {0};
	gather_text(of(self), &text);
	out->vt = VT_BSTR;
	out->bstrVal = take_string(&text);
	return S_OK;
}

static HRESULT owned_sheet(object *self, VARIANT *out) { return give_sheet(out, of(self)); }

static const member head_members[] = {
	{L"text", raw_text, put_text_content},
	{L"content", .attribute = L"content", .kind = AS_TEXT},
	{L"httpEquiv", .attribute = L"http-equiv", .kind = AS_TEXT},
	{L"charset", .attribute = L"charset", .kind = AS_TEXT},
	{L"scheme", .attribute = L"scheme", .kind = AS_TEXT},
	{L"media", .attribute = L"media", .kind = AS_TEXT},
	{L"href", .attribute = L"href", .kind = AS_ADDRESS},
	{L"rel", .attribute = L"rel", .kind = AS_TEXT},
	{L"rev", .attribute = L"rev", .kind = AS_TEXT},
	{L"target", .attribute = L"target", .kind = AS_TEXT},
	{L"src", .attribute = L"src", .kind = AS_ADDRESS},
	{L"event", .attribute = L"event", .kind = AS_TEXT},
	{L"htmlFor", .attribute = L"for", .kind = AS_TEXT},
	{L"defer", .attribute = L"defer", .kind = AS_FLAG},
	{L"version", .attribute = L"version", .kind = AS_TEXT},
	{L"profile", .attribute = L"profile", .kind = AS_TEXT},
	{L"styleSheet", owned_sheet},
	{L"sheet", owned_sheet},
	{0}};

static HRESULT map_areas(object *self, VARIANT *out) { return give_matches(out, of(self), match_tag, L"area", TRUE); }
static const member map_members[] = {{L"areas", map_areas}, {L"name", .attribute = L"name", .kind = AS_TEXT}, {0}};

/* ---- frames and objects ---- */

static HRESULT frame_window(object *self, VARIANT *out) { return give_shared(out, of(self)->content ? &of(self)->content->view->base : NULL); }
static HRESULT frame_document(object *self, VARIANT *out) { return give_shared(out, of(self)->content ? &of(self)->content->base.base : NULL); }

static HRESULT put_frame_source(object *self, VARIANT *value)
{
	put_side(self, value, L"src");
	if (of(self)->content) {
		WCHAR *const whole = join_address(of(self)->page, attribute_of(of(self), L"src"));
		if (whole)
			load_address(of(self)->content, whole, NULL);
		release_memory(whole);
	}
	return S_OK;
}

static const member frame_members[] = {
	{L"src", picture_source, put_frame_source},
	{L"contentWindow", frame_window},
	{L"contentDocument", frame_document},
	{L"name", .attribute = L"name", .kind = AS_TEXT},
	{L"scrolling", .attribute = L"scrolling", .kind = AS_TEXT},
	{L"frameBorder", .attribute = L"frameborder", .kind = AS_TEXT},
	{L"frameSpacing", .attribute = L"framespacing", .kind = AS_VALUE},
	{L"marginWidth", .attribute = L"marginwidth", .kind = AS_VALUE},
	{L"marginHeight", .attribute = L"marginheight", .kind = AS_VALUE},
	{L"noResize", .attribute = L"noresize", .kind = AS_FLAG},
	{L"rows", .attribute = L"rows", .kind = AS_TEXT},
	{L"cols", .attribute = L"cols", .kind = AS_TEXT},
	{L"allowTransparency", .attribute = L"allowtransparency", .kind = AS_FLAG},
	{0}};

static HRESULT held_object(object *self, VARIANT *out)
{
	out->vt = VT_NULL;
	if (of(self)->held && SUCCEEDED(IUnknown_QueryInterface(of(self)->held, &IID_IDispatch, (void **)&out->pdispVal)))
		out->vt = VT_DISPATCH;
	return S_OK;
}

static const member holder_members[] = {
	{L"object", held_object},
	{L"classid", .attribute = L"classid", .kind = AS_TEXT},
	{L"code", .attribute = L"code", .kind = AS_TEXT},
	{L"codeBase", .attribute = L"codebase", .kind = AS_TEXT},
	{L"codeType", .attribute = L"codetype", .kind = AS_TEXT},
	{L"data", .attribute = L"data", .kind = AS_ADDRESS},
	{L"src", .attribute = L"src", .kind = AS_ADDRESS},
	{L"standby", .attribute = L"standby", .kind = AS_TEXT},
	{L"hspace", .attribute = L"hspace", .kind = AS_NUMBER},
	{L"vspace", .attribute = L"vspace", .kind = AS_NUMBER},
	{L"altHtml", .attribute = L"alt", .kind = AS_TEXT},
	{L"valueType", .attribute = L"valuetype", .kind = AS_TEXT},
	{0}};

/* What an element that holds an object does not know, the object may. */
static BOOL held_id(node *one, const WCHAR *name, IDispatch **to, DISPID *id)
{
	LPOLESTR names = (LPOLESTR)name;
	*to = NULL;
	if (!one->held || FAILED(IUnknown_QueryInterface(one->held, &IID_IDispatch, (void **)to)))
		return FALSE;
	if (SUCCEEDED(IDispatch_GetIDsOfNames(*to, &IID_NULL, &names, 1, LOCALE_USER_DEFAULT, id)))
		return TRUE;
	IDispatch_Release(*to);
	return FALSE;
}

static BOOL find_held(object *self, const WCHAR *name, VARIANT *out)
{
	IDispatch *to;
	DISPID id;
	DISPPARAMS none = {0};
	HRESULT status;
	if (!held_id(of(self), name, &to, &id))
		return find_attribute(self, name, out);
	status = IDispatch_Invoke(to, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYGET, &none, out, NULL, NULL);
	IDispatch_Release(to);
	/* A method reads as nothing here and is called through the object itself. */
	return SUCCEEDED(status);
}

static HRESULT store_held(object *self, const WCHAR *name, VARIANT *value)
{
	IDispatch *to;
	DISPID id, put = DISPID_PROPERTYPUT;
	DISPPARAMS params = {value, &put, 1, 1};
	HRESULT status;
	if (!held_id(of(self), name, &to, &id))
		return store_attribute(self, name, value);
	status = IDispatch_Invoke(to, id, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYPUT, &params, NULL, NULL, NULL);
	IDispatch_Release(to);
	return status;
}

/* ---- classes ---- */

#define COMMON_FACES &face_IHTMLElement, &face_IHTMLElement2, &face_IHTMLElement3, &face_IHTMLElement4, &face_IHTMLElement5, &face_IHTMLElement6, \
	&face_IHTMLDOMNode, &face_IHTMLDOMNode2, &face_IHTMLUniqueName

#define EVENTS(name, dispatch) static const IID *const name##_events[] = {&dispatch, &DIID_HTMLElementEvents2, &DIID_HTMLElementEvents, NULL}

/* A class of elements: its own interfaces and members before those all elements have. */
#define ELEMENT(name, dispatch, faces, tables) \
	EVENTS(name, dispatch); \
	static const face *const name##_faces[] = {COMMON_FACES, faces, NULL}; \
	static const member *const name##_tables[] = {element_members, node_members, tables, NULL}; \
	static class_info name##_class = {name##_faces, name##_tables, destroy_node, find_attribute, store_attribute, name##_events, TRUE}

#define SET(...) __VA_ARGS__

/* Members of a class hide those of all elements, so the tables of a class come first where they share names. */
#define OWN_ELEMENT(name, dispatch, faces, tables) FINDING_ELEMENT(name, dispatch, SET(faces), SET(tables), find_attribute)
/* One whose parts are its members too. */
#define FINDING_ELEMENT(name, dispatch, faces, tables, find) \
	EVENTS(name, dispatch); \
	static const face *const name##_faces[] = {COMMON_FACES, faces, NULL}; \
	static const member *const name##_tables[] = {tables, node_members, element_members, NULL}; \
	static class_info name##_class = {name##_faces, name##_tables, destroy_node, find, store_attribute, name##_events, TRUE}

ELEMENT(generic, DIID_HTMLElementEvents2, SET(&face_IHTMLGenericElement), look_members);
ELEMENT(phrase, DIID_HTMLElementEvents2, SET(&face_IHTMLPhraseElement, &face_IHTMLPhraseElement2), look_members);
ELEMENT(span, DIID_HTMLElementEvents2, SET(&face_IHTMLSpanElement), look_members);
ELEMENT(block, DIID_HTMLElementEvents2, SET(&face_IHTMLBlockElement, &face_IHTMLBlockElement2), look_members);
ELEMENT(div, DIID_HTMLElementEvents2, SET(&face_IHTMLDivElement, &face_IHTMLBlockElement), look_members);
ELEMENT(paragraph, DIID_HTMLElementEvents2, SET(&face_IHTMLParaElement, &face_IHTMLBlockElement), look_members);
ELEMENT(heading, DIID_HTMLElementEvents2, SET(&face_IHTMLHeaderElement, &face_IHTMLBlockElement), look_members);
ELEMENT(rule, DIID_HTMLElementEvents2, SET(&face_IHTMLHRElement), look_members);
ELEMENT(breaking, DIID_HTMLElementEvents2, SET(&face_IHTMLBRElement), look_members);
ELEMENT(font, DIID_HTMLElementEvents2, SET(&face_IHTMLFontElement), look_members);
ELEMENT(base_font, DIID_HTMLElementEvents2, SET(&face_IHTMLBaseFontElement), look_members);
ELEMENT(ordered, DIID_HTMLElementEvents2, SET(&face_IHTMLOListElement, &face_IHTMLListElement), look_members);
ELEMENT(unordered, DIID_HTMLElementEvents2, SET(&face_IHTMLUListElement, &face_IHTMLListElement), look_members);
ELEMENT(list_item, DIID_HTMLElementEvents2, SET(&face_IHTMLLIElement), look_members);
ELEMENT(definitions, DIID_HTMLElementEvents2, SET(&face_IHTMLDListElement, &face_IHTMLListElement), look_members);
ELEMENT(term, DIID_HTMLElementEvents2, SET(&face_IHTMLDTElement), look_members);
ELEMENT(definition, DIID_HTMLElementEvents2, SET(&face_IHTMLDDElement), look_members);
ELEMENT(root, DIID_HTMLElementEvents2, SET(&face_IHTMLHtmlElement), head_members);
ELEMENT(head, DIID_HTMLElementEvents2, SET(&face_IHTMLHeadElement), head_members);
ELEMENT(title, DIID_HTMLElementEvents2, SET(&face_IHTMLTitleElement), head_members);
OWN_ELEMENT(meta, DIID_HTMLElementEvents2, SET(&face_IHTMLMetaElement, &face_IHTMLMetaElement2), SET(head_members, look_members));
OWN_ELEMENT(base, DIID_HTMLElementEvents2, SET(&face_IHTMLBaseElement), head_members);
OWN_ELEMENT(sheet_link, DIID_HTMLLinkElementEvents2, SET(&face_IHTMLLinkElement, &face_IHTMLLinkElement2, &face_IHTMLLinkElement3), SET(head_members, look_members));
OWN_ELEMENT(sheet, DIID_HTMLStyleElementEvents2, SET(&face_IHTMLStyleElement), SET(head_members, look_members));
OWN_ELEMENT(script, DIID_HTMLScriptEvents2, SET(&face_IHTMLScriptElement, &face_IHTMLScriptElement2), SET(head_members, look_members));
OWN_ELEMENT(body, DIID_HTMLTextContainerEvents2, SET(&face_IHTMLBodyElement, &face_IHTMLBodyElement2, &face_IHTMLTextContainer), SET(body_members, look_members));
OWN_ELEMENT(anchor, DIID_HTMLAnchorEvents2, SET(&face_IHTMLAnchorElement, &face_IHTMLAnchorElement2), link_members);
OWN_ELEMENT(area, DIID_HTMLAreaEvents2, SET(&face_IHTMLAreaElement), link_members);
OWN_ELEMENT(map, DIID_HTMLMapEvents2, SET(&face_IHTMLMapElement), map_members);
OWN_ELEMENT(image, DIID_HTMLImgEvents2, SET(&face_IHTMLImgElement, &face_IHTMLImgElement2), picture_members);
OWN_ELEMENT(table, DIID_HTMLTableEvents2, SET(&face_IHTMLTable, &face_IHTMLTable2, &face_IHTMLTable3), SET(table_members, look_members));
OWN_ELEMENT(section, DIID_HTMLElementEvents2, SET(&face_IHTMLTableSection, &face_IHTMLTableSection2), SET(section_members, look_members));
OWN_ELEMENT(row, DIID_HTMLElementEvents2, SET(&face_IHTMLTableRow, &face_IHTMLTableRow2, &face_IHTMLTableRow3), SET(row_members, look_members));
OWN_ELEMENT(cell, DIID_HTMLTextContainerEvents2, SET(&face_IHTMLTableCell, &face_IHTMLTableCell2, &face_IHTMLTextContainer), SET(cell_members, look_members));
OWN_ELEMENT(column, DIID_HTMLElementEvents2, SET(&face_IHTMLTableCol, &face_IHTMLTableCol2), SET(cell_members, look_members));
OWN_ELEMENT(caption, DIID_HTMLTextContainerEvents2, SET(&face_IHTMLTableCaption, &face_IHTMLTextContainer), look_members);
FINDING_ELEMENT(form, DIID_HTMLFormElementEvents2, SET(&face_IHTMLFormElement, &face_IHTMLFormElement2, &face_IHTMLFormElement3), form_members, find_in_form);
OWN_ELEMENT(field, DIID_HTMLInputTextElementEvents2, SET(&face_IHTMLInputElement, &face_IHTMLInputElement2, &face_IHTMLInputTextElement, &face_IHTMLInputButtonElement, &face_IHTMLInputHiddenElement, &face_IHTMLInputFileElement, &face_IHTMLOptionButtonElement, &face_IHTMLControlElement), input_members);
FINDING_ELEMENT(choice, DIID_HTMLSelectElementEvents2, SET(&face_IHTMLSelectElement, &face_IHTMLSelectElement2, &face_IHTMLSelectElement4, &face_IHTMLControlElement), select_members, find_in_list);
OWN_ELEMENT(option, DIID_HTMLElementEvents2, SET(&face_IHTMLOptionElement, &face_IHTMLOptionElement3), option_members);
OWN_ELEMENT(text_area, DIID_HTMLInputTextElementEvents2, SET(&face_IHTMLTextAreaElement, &face_IHTMLControlElement, &face_IHTMLTextContainer), textarea_members);
OWN_ELEMENT(button, DIID_HTMLButtonElementEvents2, SET(&face_IHTMLButtonElement, &face_IHTMLControlElement, &face_IHTMLTextContainer), button_members);
OWN_ELEMENT(label, DIID_HTMLLabelEvents2, SET(&face_IHTMLLabelElement, &face_IHTMLLabelElement2), label_members);
ELEMENT(field_set, DIID_HTMLTextContainerEvents2, SET(&face_IHTMLFieldSetElement, &face_IHTMLFieldSetElement2, &face_IHTMLTextContainer), look_members);
ELEMENT(legend, DIID_HTMLTextContainerEvents2, SET(&face_IHTMLLegendElement, &face_IHTMLLegendElement2, &face_IHTMLTextContainer), look_members);
OWN_ELEMENT(frame_set, DIID_HTMLControlElementEvents2, SET(&face_IHTMLFrameSetElement), SET(frame_members, look_members));
OWN_ELEMENT(frame, DIID_HTMLFrameSiteEvents2, SET(&face_IHTMLFrameBase, &face_IHTMLFrameBase2, &face_IHTMLFrameElement, &face_IHTMLFrameElement3, &face_IHTMLControlElement), SET(frame_members, look_members));
OWN_ELEMENT(inner_frame, DIID_HTMLFrameSiteEvents2, SET(&face_IHTMLFrameBase, &face_IHTMLFrameBase2, &face_IHTMLIFrameElement, &face_IHTMLIFrameElement2, &face_IHTMLIFrameElement3, &face_IHTMLControlElement), SET(frame_members, look_members));
OWN_ELEMENT(parameter, DIID_HTMLElementEvents2, SET(&face_IHTMLParamElement), SET(holder_members, look_members));
ELEMENT(silent, DIID_HTMLElementEvents2, SET(&face_IHTMLNoShowElement), look_members);
ELEMENT(marquee, DIID_HTMLMarqueeElementEvents2, SET(&face_IHTMLMarqueeElement, &face_IHTMLControlElement, &face_IHTMLTextContainer), look_members);

EVENTS(holder, DIID_HTMLObjectElementEvents2);
static const face *const holder_faces[] = {COMMON_FACES, &face_IHTMLObjectElement, &face_IHTMLObjectElement2, &face_IHTMLControlElement, NULL};
static const member *const holder_tables[] = {holder_members, node_members, element_members, look_members, NULL};
static class_info holder_class = {holder_faces, holder_tables, destroy_node, find_held, store_held, holder_events, TRUE};

static const face *const plugin_faces[] = {COMMON_FACES, &face_IHTMLEmbedElement, &face_IHTMLControlElement, NULL};
static class_info plugin_class = {plugin_faces, holder_tables, destroy_node, find_held, store_held, holder_events, TRUE};

/* A comment is an element of a kind for this browser. */
static const member comment_members[] = {
	{L"tagName", data_text},
	{L"text", comment_markup, put_node_value},
	{L"parentElement", parent_element},
	{L"document", node_document},
	{L"sourceIndex", source_index},
	{L"outerHTML", comment_markup},
	{0}};
static const face *const comment_faces[] = {&face_IHTMLCommentElement, &face_IHTMLCommentElement2, &face_IHTMLElement, &face_IHTMLDOMNode, &face_IHTMLDOMNode2, NULL};
static const member *const comment_tables[] = {node_members, data_members, comment_members, NULL};
class_info comment_class = {comment_faces, comment_tables, destroy_node};

/* In the order of their names. */
static const tag_info tags[] = {
	{L"a", &anchor_class, 0},
	{L"abbr", &phrase_class, 0},
	{L"acronym", &phrase_class, 0},
	{L"address", &block_class, TAG_BLOCK},
	{L"applet", &holder_class, 0},
	{L"area", &area_class, TAG_VOID},
	{L"article", &generic_class, TAG_BLOCK},
	{L"aside", &generic_class, TAG_BLOCK},
	{L"b", &phrase_class, 0},
	{L"base", &base_class, TAG_VOID | TAG_BLOCK},
	{L"basefont", &base_font_class, TAG_VOID},
	{L"bdo", &phrase_class, 0},
	{L"bgsound", &generic_class, TAG_VOID},
	{L"big", &phrase_class, 0},
	{L"blockquote", &block_class, TAG_BLOCK},
	{L"body", &body_class, TAG_BLOCK},
	{L"br", &breaking_class, TAG_VOID | TAG_BLOCK},
	{L"button", &button_class, TAG_FIELD},
	{L"caption", &caption_class, TAG_BLOCK},
	{L"center", &block_class, TAG_BLOCK},
	{L"cite", &phrase_class, 0},
	{L"code", &phrase_class, 0},
	{L"col", &column_class, TAG_VOID | TAG_BLOCK},
	{L"colgroup", &column_class, TAG_BLOCK},
	{L"dd", &definition_class, TAG_BLOCK},
	{L"del", &phrase_class, 0},
	{L"dfn", &phrase_class, 0},
	{L"dir", &unordered_class, TAG_BLOCK},
	{L"div", &div_class, TAG_BLOCK},
	{L"dl", &definitions_class, TAG_BLOCK},
	{L"dt", &term_class, TAG_BLOCK},
	{L"em", &phrase_class, 0},
	{L"embed", &plugin_class, TAG_VOID},
	{L"fieldset", &field_set_class, TAG_BLOCK},
	{L"font", &font_class, 0},
	{L"footer", &generic_class, TAG_BLOCK},
	{L"form", &form_class, TAG_BLOCK},
	{L"frame", &frame_class, TAG_VOID | TAG_BLOCK},
	{L"frameset", &frame_set_class, TAG_BLOCK},
	{L"h1", &heading_class, TAG_BLOCK},
	{L"h2", &heading_class, TAG_BLOCK},
	{L"h3", &heading_class, TAG_BLOCK},
	{L"h4", &heading_class, TAG_BLOCK},
	{L"h5", &heading_class, TAG_BLOCK},
	{L"h6", &heading_class, TAG_BLOCK},
	{L"head", &head_class, TAG_BLOCK},
	{L"header", &generic_class, TAG_BLOCK},
	{L"hr", &rule_class, TAG_VOID | TAG_BLOCK},
	{L"html", &root_class, TAG_BLOCK},
	{L"i", &phrase_class, 0},
	{L"iframe", &inner_frame_class, TAG_RAW},
	{L"img", &image_class, TAG_VOID},
	{L"input", &field_class, TAG_VOID | TAG_FIELD},
	{L"ins", &phrase_class, 0},
	{L"kbd", &phrase_class, 0},
	{L"label", &label_class, 0},
	{L"legend", &legend_class, TAG_BLOCK},
	{L"li", &list_item_class, TAG_BLOCK},
	{L"link", &sheet_link_class, TAG_VOID | TAG_BLOCK},
	{L"listing", &block_class, TAG_BLOCK},
	{L"main", &generic_class, TAG_BLOCK},
	{L"map", &map_class, 0},
	{L"marquee", &marquee_class, 0},
	{L"menu", &unordered_class, TAG_BLOCK},
	{L"meta", &meta_class, TAG_VOID | TAG_BLOCK},
	{L"nav", &generic_class, TAG_BLOCK},
	{L"nobr", &phrase_class, 0},
	{L"noembed", &silent_class, TAG_RAW},
	{L"noframes", &silent_class, TAG_RAW},
	{L"noscript", &silent_class, TAG_BLOCK},
	{L"object", &holder_class, 0},
	{L"ol", &ordered_class, TAG_BLOCK},
	{L"optgroup", &generic_class, TAG_BLOCK},
	{L"option", &option_class, TAG_BLOCK},
	{L"p", &paragraph_class, TAG_BLOCK},
	{L"param", &parameter_class, TAG_VOID | TAG_BLOCK},
	{L"plaintext", &block_class, TAG_BLOCK | TAG_RAW},
	{L"pre", &block_class, TAG_BLOCK},
	{L"q", &phrase_class, 0},
	{L"s", &phrase_class, 0},
	{L"samp", &phrase_class, 0},
	{L"script", &script_class, TAG_RAW | TAG_BLOCK},
	{L"section", &generic_class, TAG_BLOCK},
	{L"select", &choice_class, TAG_FIELD},
	{L"small", &phrase_class, 0},
	{L"span", &span_class, 0},
	{L"strike", &phrase_class, 0},
	{L"strong", &phrase_class, 0},
	{L"style", &sheet_class, TAG_RAW | TAG_BLOCK},
	{L"sub", &phrase_class, 0},
	{L"sup", &phrase_class, 0},
	{L"table", &table_class, TAG_BLOCK},
	{L"tbody", &section_class, TAG_BLOCK},
	{L"td", &cell_class, TAG_BLOCK},
	{L"textarea", &text_area_class, TAG_FIELD},
	{L"tfoot", &section_class, TAG_BLOCK},
	{L"th", &cell_class, TAG_BLOCK},
	{L"thead", &section_class, TAG_BLOCK},
	{L"title", &title_class, TAG_BLOCK},
	{L"tr", &row_class, TAG_BLOCK},
	{L"tt", &phrase_class, 0},
	{L"u", &phrase_class, 0},
	{L"ul", &unordered_class, TAG_BLOCK},
	{L"var", &phrase_class, 0},
	{L"wbr", &generic_class, TAG_VOID},
	{L"xmp", &block_class, TAG_BLOCK | TAG_RAW}};

const tag_info *find_tag(const WCHAR *name)
{
	static const tag_info unknown = {L"", &generic_class, 0};
	int low = 0, high = ARRAYSIZE(tags);
	while (low < high) {
		const int middle = (low + high) / 2, order = CompareStringOrdinal(tags[middle].name, -1, name, -1, TRUE) - CSTR_EQUAL;
		if (!order)
			return tags + middle;
		if (order < 0)
			low = middle + 1;
		else
			high = middle;
	}
	return &unknown;
}
