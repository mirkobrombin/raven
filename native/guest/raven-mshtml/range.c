/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: ranges of text and the selection. A range is counted in the characters of the texts under one node, or of what a field
 * holds; it follows no change that others make to the page. */
#include "page.h"

typedef struct {
	object base;
	node *top;
	int start, end;
} range;

static range *of(object *self) { return (range *)self; }

static void destroy_range(object *self) { object_drop(&of(self)->top->base); }

static BOOL is_field(const node *top)
{
	return is_tag(top, L"textarea") || (is_tag(top, L"input") && (!lstrcmpW(input_type(top), L"text") || !lstrcmpW(input_type(top), L"password")));
}

/* Texts that no reader sees do not count. */
static BOOL counts(const node *one)
{
	return one->type == NODE_TEXT && !is_tag(one->parent, L"script") && !is_tag(one->parent, L"style") && !is_tag(one->parent, L"title");
}

static WCHAR *whole_text(const range *self)
{
	builder text = {0};
	const node *one;
	if (is_field(self->top))
		return field_value(self->top);
	for (one = self->top; one; one = node_after((node *)one, self->top))
		if (counts(one))
			add_text(&text, one->text);
	return text.text ? text.text : copy_text(L"");
}

static int whole_length(const range *self)
{
	WCHAR *const text = whole_text(self);
	const int length = lstrlenW(text ? text : L"");
	release_memory(text);
	return length;
}

/* The text node a place lies in, with the place within it. At the border of two it is the end of the first, or the beginning of the second. */
static node *node_at(const range *self, int place, BOOL second, int *within)
{
	node *one, *last = NULL;
	for (one = self->top; one; one = node_after(one, self->top)) {
		int length;
		if (!counts(one))
			continue;
		length = lstrlenW(one->text);
		if (place < length || (place == length && !second)) {
			*within = place;
			return one;
		}
		place -= length;
		last = one;
	}
	*within = last ? lstrlenW(last->text) : 0;
	return last;
}

/* Where a node's own text begins, or -1 when it is not under the range's node. */
static int place_of(const range *self, const node *inner)
{
	const node *one;
	int place = 0;
	for (one = self->top; one; one = node_after((node *)one, self->top)) {
		if (one == inner)
			return place;
		if (counts(one))
			place += lstrlenW(one->text);
	}
	return -1;
}

static HRESULT give_part(VARIANT *out, node *top, int start, int end);

static void write_node_text(node *one, const WCHAR *text)
{
	WCHAR *const own = copy_text(text);
	if (!own)
		return;
	release_memory(one->text);
	one->text = own;
	page_changed(one->page);
}

/* Takes the text of the range out of its nodes. */
static void cut(range *self)
{
	int at = 0;
	node *one;
	for (one = self->top; one; one = node_after(one, self->top)) {
		int length, from, to;
		if (!counts(one))
			continue;
		length = lstrlenW(one->text);
		from = max(self->start - at, 0);
		to = min(self->end - at, length);
		at += length;
		if (from < to) {
			builder text = {0};
			add_part(&text, one->text, from);
			add_text(&text, one->text + to);
			write_node_text(one, text.text ? text.text : L"");
			release_memory(text.text);
		}
	}
	self->end = self->start;
}

static HRESULT get_text(object *self, VARIANT *out)
{
	WCHAR *const text = whole_text(of(self));
	const int length = lstrlenW(text ? text : L""), start = min(of(self)->start, length), end = min(of(self)->end, length);
	out->vt = VT_BSTR;
	out->bstrVal = SysAllocStringLen(text ? text + start : L"", end - start);
	release_memory(text);
	return S_OK;
}

static HRESULT put_text(object *self, VARIANT *value)
{
	range *const own = of(self);
	const BSTR given = text_of(value);
	if (is_field(own->top)) {
		WCHAR *const text = whole_text(own);
		builder made = {0};
		add_part(&made, text, own->start);
		add_text(&made, given);
		add_text(&made, text + own->end);
		set_field_value(own->top, made.text ? made.text : L"");
		release_memory(made.text);
		release_memory(text);
	} else {
		int within;
		node *at;
		cut(own);
		if ((at = node_at(own, own->start, FALSE, &within))) {
			builder made = {0};
			add_part(&made, at->text, within);
			add_text(&made, given);
			add_text(&made, at->text + within);
			write_node_text(at, made.text ? made.text : L"");
			release_memory(made.text);
		} else if ((at = node_create(own->top->page, NODE_TEXT, given))) {
			node_insert(own->top->type == NODE_DOCUMENT && own->top->last ? own->top->last : own->top, at, NULL);
			object_drop(&at->base);
		}
	}
	own->end = own->start + SysStringLen(given);
	SysFreeString(given);
	return S_OK;
}

static HRESULT get_markup(object *self, VARIANT *out)
{
	const range *const own = of(self);
	builder text = {0};
	if (own->start <= 0 && own->end >= whole_length(own) && !is_field(own->top)) {
		write_markup(own->top, FALSE, &text);
	} else {
		VARIANT plain;
		const WCHAR *at;
		get_text(self, &plain);
		for (at = plain.bstrVal; *at; ++at)
			if (*at == '<')
				add_text(&text, L"&lt;");
			else if (*at == '>')
				add_text(&text, L"&gt;");
			else if (*at == '&')
				add_text(&text, L"&amp;");
			else
				add_char(&text, *at);
		VariantClear(&plain);
	}
	out->vt = VT_BSTR;
	out->bstrVal = take_string(&text);
	return S_OK;
}
