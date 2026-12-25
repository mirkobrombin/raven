/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: the tree of a page and its markup. A node in a tree holds one reference of its own kind, the tree's; what programs hold
 * beside it lives on when the page goes, in an empty page kept for such nodes. */
#include "page.h"

/* ---- the life of nodes ---- */

/* The page of nodes that lost theirs. */
document *nowhere(void)
{
	static document *made;
	if (!made) {
		/* It does not count among what keeps the library loaded. */
		if ((made = document_create(NULL, NULL)))
			InterlockedDecrement(&objects);
	}
	return made;
}

node *node_create(document *page, int type, const WCHAR *text)
{
	const tag_info *const tag = type == NODE_ELEMENT ? find_tag(text) : NULL;
	class_info *const kind = tag ? tag->kind : type == NODE_TEXT ? &text_class : type == NODE_DOCUMENT_FRAGMENT ? &fragment_class : &comment_class;
	node *const made = object_create(kind, sizeof *made);
	if (!made)
		return NULL;
	made->page = page;
	made->type = type;
	made->tag = tag;
	made->number = -1;
	made->chosen = -1;
	made->text = copy_text(text);
	if (type == NODE_ELEMENT)
		CharLowerW(made->text);
	return made;
}

/* What the page keeps about a node that leaves its tree. */
static void forget(node *one)
{
	document *const page = one->page;
	if (one->number >= 0 && one->number < page->number_count && page->numbered[one->number] == one)
		page->numbered[one->number] = NULL;
	one->number = -1;
	if (page->active == one)
		page->active = NULL;
	if (page->hovered == one)
		page->hovered = NULL;
	if (page->pressed == one)
		page->pressed = NULL;
	if (page->selected_from == one)
		page->selected_from = NULL;
	if (page->writing == one)
		page->writing = NULL;
	if (one->control) {
		const HWND gone = one->control;
		one->control = NULL;
		DestroyWindow(gone);
	}
}

static void unlink_node(node *child)
{
	node *const parent = child->parent;
	if (!parent)
		return;
	if (child->previous)
		child->previous->next = child->next;
	else
		parent->first = child->next;
	if (child->next)
		child->next->previous = child->previous;
	else
		parent->last = child->previous;
	child->parent = child->previous = child->next = NULL;
}

/* Gives a subtree to another page. */
static void adopt(node *top, document *page)
{
	node *one;
	for (one = top; one; one = node_after(one, top)) {
		if (one->page != page)
			forget(one);
		one->page = page;
	}
}

void node_release_tree(node *top)
{
	node *child;
	while ((child = top->first)) {
		unlink_node(child);
		/* A child somebody holds becomes the top of its own tree. */
		if (child->base.references > 1)
			adopt(child, nowhere());
		object_drop(&child->base);
	}
}

/* The part of an element or a text that every class of nodes frees. */
void destroy_node(object *self)
{
	node *const one = (node *)self;
	int index;
	forget(one);
	node_release_tree(one);
	for (index = 0; index < one->attribute_count; ++index) {
		release_memory(one->attributes[index].name);
		release_memory(one->attributes[index].value);
	}
	release_memory(one->attributes);
	release_memory(one->text);
	release_memory(one->value);
	if (one->content) {
		one->content->frame = NULL;
		one->content->outer = NULL;
		object_drop(&one->content->base.base);
	}
	stop_object(one);
}

/* ---- the shape of the tree ---- */

node *node_skip(node *at, const node *top)
{
	while (at && at != top) {
		if (at->next)
			return at->next;
		at = at->parent;
	}
	return NULL;
}

node *node_after(node *at, const node *top) { return at->first ? at->first : node_skip(at, top); }

BOOL node_within(const node *one, const node *top)
{
	for (; one; one = one->parent)
		if (one == top)
			return TRUE;
	return FALSE;
}

BOOL is_tag(const node *one, const WCHAR *name) { return one && one->type == NODE_ELEMENT && !lstrcmpiW(one->text, name); }

void node_insert(node *parent, node *child, node *before)
{
	if (child == before)
		return;
	if (child->type == NODE_DOCUMENT_FRAGMENT) {
		node *one;
		while ((one = child->first)) {
			object_add(&one->base);
			node_insert(parent, one, before);
			object_drop(&one->base);
		}
		return;
	}
	object_add(&child->base);
	if (child->parent)
		node_remove(child);
	if (child->page != parent->page)
		adopt(child, parent->page);
	child->parent = parent;
	child->next = before;
	child->previous = before ? before->previous : parent->last;
	if (child->previous)
		child->previous->next = child;
	else
		parent->first = child;
	if (before)
		before->previous = child;
	else
		parent->last = child;
	page_changed(parent->page);
}

void node_remove(node *child)
{
	document *const page = child->page;
	node *one;
	if (!child->parent)
		return;
	for (one = child; one; one = node_after(one, child))
		forget(one);
	unlink_node(child);
	object_drop(&child->base);
	page_changed(page);
}

node *node_copy(node *from, BOOL deep)
{
	node *const made = node_create(from->page, from->type, from->text), *child;
	int index;
	if (!made)
		return NULL;
	for (index = 0; index < from->attribute_count; ++index)
		set_attribute(made, from->attributes[index].name, from->attributes[index].value);
	made->value = copy_text(from->value);
	made->changed = from->changed;
	made->checked = from->checked;
	made->checked_set = from->checked_set;
	/* A script that ran does not run again as a copy. */
	made->ready = from->ready;
	for (child = deep ? from->first : NULL; child; child = child->next) {
		node *const own = node_copy(child, TRUE);
		if (own) {
			node_insert(made, own, NULL);
			object_drop(&own->base);
		}
	}
	return made;
}

/* ---- attributes ---- */

static int attribute_index(const node *one, const WCHAR *name)
{
	int index;
	for (index = 0; index < one->attribute_count; ++index)
		if (!lstrcmpiW(one->attributes[index].name, name))
			return index;
	return -1;
}

const WCHAR *attribute_of(const node *one, const WCHAR *name)
{
	const int index = attribute_index(one, name);
	return index < 0 ? NULL : one->attributes[index].value;
}

void set_attribute(node *one, const WCHAR *name, const WCHAR *value)
{
	int index = attribute_index(one, name);
	WCHAR *const own = copy_text(value ? value : L"");
	if (!own)
		return;
	if (index < 0) {
		attribute *const grown = resize(one->attributes, (one->attribute_count + 1) * sizeof *grown);
		if (!grown) {
			release_memory(own);
			return;
		}
		one->attributes = grown;
		index = one->attribute_count++;
		grown[index].name = copy_text(name);
		if (grown[index].name)
			CharLowerW(grown[index].name);
	} else {
		release_memory(one->attributes[index].value);
	}
	one->attributes[index].value = own;
	if (!StrCmpNIW(name, L"on", 2))
		forget_handler(&one->base, name);
	page_changed(one->page);
}

void drop_attribute(node *one, const WCHAR *name)
{
	const int index = attribute_index(one, name);
	if (index < 0)
		return;
	release_memory(one->attributes[index].name);
	release_memory(one->attributes[index].value);
	--one->attribute_count;
	MoveMemory(one->attributes + index, one->attributes + index + 1, (one->attribute_count - index) * sizeof *one->attributes);
	page_changed(one->page);
}

node *find_by_id(document *page, const WCHAR *id, BOOL names_too)
{
	node *one;
	if (!id || !*id)
		return NULL;
	for (one = &page->base; one; one = node_after(one, &page->base)) {
		const WCHAR *own;
		if (one->type != NODE_ELEMENT)
			continue;
		if ((own = attribute_of(one, L"id")) && !lstrcmpW(own, id))
			return one;
		if (names_too && (own = attribute_of(one, L"name")) && !lstrcmpiW(own, id))
			return one;
	}
	return NULL;
}

/* ---- markup in ---- */

typedef struct {
	node *top, *at, *before;
} growth;

static void grow(growth *into, node *made)
{
	node_insert(into->at, made, into->at == into->top ? into->before : NULL);
	object_drop(&made->base);
}

static void open_tag(void *context, const char *tag, int count, const char *const *names, const char *const *values)
{
	growth *const into = context;
	WCHAR *const name = widen(tag, -1, CP_UTF8);
	node *const made = name ? node_create(into->at->page, NODE_ELEMENT, name) : NULL;
	int index;
	release_memory(name);
	if (!made)
		return;
	for (index = 0; index < count; ++index) {
		WCHAR *const own = widen(names[index], -1, CP_UTF8), *const value = widen(values[index] ? values[index] : "", -1, CP_UTF8);
		/* The first of two attributes with one name counts. */
		if (own && value && !attribute_of(made, own))
			set_attribute(made, own, value);
		release_memory(own);
		release_memory(value);
	}
	grow(into, made);
	into->at = made;
}

static void close_tag(void *context)
{
	growth *const into = context;
	if (into->at != into->top)
		into->at = into->at->parent;
}

static BOOL is_blank(const char *text)
{
	return !text[strspn(text, " \t\r\n\f")];
}

/* White space between blocks shows nowhere, and this browser never made nodes of it. */
static BOOL is_padding(const growth *into, const char *text)
{
	const node *const previous = into->at == into->top && into->before ? into->before->previous : into->at->last;
	const node *one;
	if (!is_blank(text))
		return FALSE;
	for (one = into->at; one; one = one->parent)
		if (is_tag(one, L"pre") || is_tag(one, L"textarea") || is_tag(one, L"xmp"))
			return FALSE;
	if (previous)
		return previous->type != NODE_TEXT && (previous->type != NODE_ELEMENT || previous->tag->flags & TAG_BLOCK);
	return into->at->type != NODE_ELEMENT || (into->at->tag->flags & TAG_BLOCK) != 0;
}

static void add_node(growth *into, int type, const char *text)
{
	WCHAR *const own = widen(text, -1, CP_UTF8);
	node *const made = own ? node_create(into->at->page, type, own) : NULL;
	release_memory(own);
	if (made)
		grow(into, made);
}

static void take_text(void *context, const char *text)
{
	if (!is_padding(context, text))
		add_node(context, NODE_TEXT, text);
}

static void take_comment(void *context, const char *text) { add_node(context, NODE_COMMENT, text); }

static void take_doctype(void *context, const char *name, const char *public_id, const char *system_id)
{
	growth *const into = context;
	/* What comes without a document type, or with one of the old ones that name no address, is laid out as the first browsers did. */
	into->top->page->quirks = public_id && *public_id && !(system_id && *system_id);
	add_node(into, NODE_DOCUMENT_TYPE, name && *name ? name : "html");
}

BOOL parse_into(node *parent, node *before, const WCHAR *markup, BOOL whole)
{
	static const html_sink sink = {open_tag, close_tag, take_text, take_comment, take_doctype};
	growth into = {parent, parent, before};
	char *const text = narrow(markup, -1), *tag;
	BOOL done;
	if (!text)
		return FALSE;
	if (whole)
		parent->page->quirks = TRUE;
	tag = whole ? NULL : narrow(parent->type == NODE_ELEMENT ? parent->text : L"body", -1);
	done = html_walk(text, lstrlenA(text), tag, &sink, &into);
	release_memory(text);
	release_memory(tag);
	return done;
}

/* ---- markup out ---- */

static void add_escaped(builder *into, const WCHAR *text, BOOL quoted)
{
	const WCHAR *from = text;
	for (; *text; ++text) {
		const WCHAR *const name = *text == '&' ? L"&amp;" : *text == 0xa0 ? L"&nbsp;" : quoted ? (*text == '"' ? L"&quot;" : NULL)
			: *text == '<' ? L"&lt;" : *text == '>' ? L"&gt;" : NULL;
		if (!name)
			continue;
		add_part(into, from, (int)(text - from));
		add_text(into, name);
		from = text + 1;
	}
	add_text(into, from);
}

static void add_attribute(builder *into, const WCHAR *name, const WCHAR *value)
{
	add_char(into, ' ');
	add_text(into, name);
	add_text(into, L"=\"");
	add_escaped(into, value, TRUE);
	add_char(into, '"');
}

void write_markup(const node *one, BOOL outer, builder *into)
{
	const node *child;
	int index;
	if (!outer) {
		for (child = one->first; child; child = child->next)
			write_markup(child, TRUE, into);
		return;
	}
	switch (one->type) {
	case NODE_TEXT:
		if (one->parent && one->parent->type == NODE_ELEMENT && one->parent->tag->flags & TAG_RAW)
			add_text(into, one->text);
		else
			add_escaped(into, one->text, FALSE);
		return;
	case NODE_COMMENT:
		add_text(into, L"<!--");
		add_text(into, one->text);
		add_text(into, L"-->");
		return;
	case NODE_DOCUMENT_TYPE:
		add_text(into, L"<!DOCTYPE ");
		add_text(into, one->text);
		add_char(into, '>');
		return;
	case NODE_ELEMENT:
		break;
	default:
		write_markup(one, FALSE, into);
		return;
	}
	add_char(into, '<');
	add_text(into, one->text);
	for (index = 0; index < one->attribute_count; ++index)
		add_attribute(into, one->attributes[index].name, one->attributes[index].value);
	add_char(into, '>');
	if (one->tag->flags & TAG_VOID)
		return;
	write_markup(one, FALSE, into);
	add_text(into, L"</");
	add_text(into, one->text);
	add_char(into, '>');
}

static BOOL draws_itself(const node *one)
{
	static const WCHAR *const names[] = {L"input", L"select", L"textarea", L"object", L"embed", L"iframe", L"applet"};
	int index;
	for (index = 0; index < ARRAYSIZE(names); ++index)
		if (!lstrcmpW(one->text, names[index]))
			return TRUE;
	return FALSE;
}

static int number_node(document *page, node *one)
{
	if (page->number_count >= page->number_room) {
		const int room = page->number_room * 2 + 256;
		node **const grown = resize(page->numbered, room * sizeof *grown);
		if (!grown)
			return -1;
		page->numbered = grown;
		page->number_room = room;
	}
	page->numbered[page->number_count] = one;
	return one->number = page->number_count++;
}

static void write_part(document *page, node *one, builder *into)
{
	node *child;
	WCHAR number[16];
	int index;
	if (one->type == NODE_TEXT) {
		if (one->parent->type == NODE_ELEMENT && one->parent->tag->flags & TAG_RAW)
			add_text(into, one->text);
		else
			add_escaped(into, one->text, FALSE);
		return;
	}
	if (one->type != NODE_ELEMENT || is_tag(one, L"script"))
		return;
	if (is_sheet(one)) {
		if (attribute_of(one, L"disabled"))
			return;
		/* A sheet from elsewhere that a script changed goes in as the page's own. */
		if (one->value) {
			add_text(into, L"<style>");
			add_text(into, one->value);
			add_text(into, L"</style>");
			return;
		}
	}
	add_char(into, '<');
	add_text(into, one->text);
	wsprintfW(number, L"%d", number_node(page, one));
	add_attribute(into, L"raven-node", number);
	for (index = 0; index < one->attribute_count; ++index) {
		const attribute *const own = one->attributes + index;
		/* The engine under this one tells a link to a style sheet by small letters. */
		if (!lstrcmpW(own->name, L"rel") || !lstrcmpW(own->name, L"type") || !lstrcmpW(own->name, L"align")) {
			WCHAR *const small = copy_text(own->value);
			if (small)
				add_attribute(into, own->name, CharLowerW(small));
			release_memory(small);
		} else {
			add_attribute(into, own->name, own->value);
		}
	}
	add_char(into, '>');
	if (one->tag->flags & TAG_VOID)
		return;
	for (child = draws_itself(one) ? NULL : one->first; child; child = child->next)
		write_part(page, child, into);
	add_text(into, L"</");
	add_text(into, one->text);
	add_char(into, '>');
}

void write_layout(document *page, builder *into)
{
	node *child;
	int index;
	for (index = 0; index < page->number_count; ++index)
		if (page->numbered[index])
			page->numbered[index]->number = -1;
	page->number_count = 0;
	if (!page->quirks)
		add_text(into, L"<!DOCTYPE html>");
	for (child = page->base.first; child; child = child->next)
		write_part(page, child, into);
}

/* The text a reader sees, with the breaks of lines. */
static void write_words(const node *one, builder *into, BOOL kept)
{
	const node *child;
	const WCHAR *text;
	if (one->type == NODE_TEXT) {
		for (text = one->text; *text; ++text) {
			const BOOL blank = *text == ' ' || *text == '\t' || *text == '\r' || *text == '\n';
			if (kept || !blank)
				add_char(into, *text == 0xa0 ? ' ' : *text);
			else if (into->length && into->text[into->length - 1] != ' ' && into->text[into->length - 1] != '\n')
				add_char(into, ' ');
		}
		return;
	}
	if (one->type == NODE_COMMENT || one->type == NODE_DOCUMENT_TYPE || is_tag(one, L"script") || is_tag(one, L"style") || is_tag(one, L"head"))
		return;
	if (is_tag(one, L"br")) {
		add_text(into, L"\r\n");
		return;
	}
	if (is_tag(one, L"textarea")) {
		WCHAR *const value = field_value((node *)one);
		add_text(into, value);
		release_memory(value);
		return;
	}
	for (child = one->first; child; child = child->next) {
		const BOOL block = child->type == NODE_ELEMENT && child->tag->flags & TAG_BLOCK && !is_tag(child, L"td") && !is_tag(child, L"th");
		if (block && into->length && into->text[into->length - 1] != '\n')
			add_text(into, L"\r\n");
		if ((is_tag(child, L"td") || is_tag(child, L"th")) && child->previous)
			add_char(into, ' ');
		write_words(child, into, kept || is_tag(child, L"pre"));
		if (block && child->next && into->length && into->text[into->length - 1] != '\n')
			add_text(into, L"\r\n");
	}
}

void write_text(const node *one, builder *into)
{
	const int from = into->length;
	write_words(one, into, is_tag(one, L"pre"));
	while (into->length > from && (into->text[into->length - 1] == ' ' || into->text[into->length - 1] == '\n' || into->text[into->length - 1] == '\r'))
		into->text[--into->length] = 0;
}
