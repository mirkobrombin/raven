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
