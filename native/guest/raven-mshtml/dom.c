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
