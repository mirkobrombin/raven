/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: lists of nodes. A list by a rule looks at the page each time it is asked; one of given nodes stays as it is. */
#include "page.h"

typedef struct {
	object base;
	node *top;
	matches test;
	WCHAR *what;
	BOOL deep;
	/* Given nodes, or attributes by the names they have. */
	node **nodes;
	int count;
} collection;

static collection *of(object *self) { return (collection *)self; }

static void destroy_collection(object *self)
{
	collection *const list = of(self);
	int index;
	for (index = 0; index < list->count; ++index)
		object_drop(&list->nodes[index]->base);
	release_memory(list->nodes);
	release_memory(list->what);
	if (list->top)
		object_drop(&list->top->base);
}

node *collection_item(object *self, int index)
{
	const collection *const list = of(self);
	node *one;
	if (index < 0)
		return NULL;
	if (!list->test)
		return index < list->count ? list->nodes[index] : NULL;
	for (one = list->top->first; one; one = list->deep ? node_after(one, list->top) : one->next)
		if (list->test(one, list->what) && !index--)
			return one;
	return NULL;
}

int collection_length(object *self)
{
	const collection *const list = of(self);
	node *one;
	int count = 0;
	if (!list->test)
		return list->count;
	for (one = list->top->first; one; one = list->deep ? node_after(one, list->top) : one->next)
		count += list->test(one, list->what) != 0;
	return count;
}

static HRESULT get_length(object *self, VARIANT *out) { return give_number(out, collection_length(self)); }
static HRESULT put_length(object *self, VARIANT *value) { return S_OK; }

static BOOL is_called(const node *one, const WCHAR *name)
{
	const WCHAR *own;
	if (one->type != NODE_ELEMENT)
		return FALSE;
	return ((own = attribute_of(one, L"id")) && !lstrcmpiW(own, name)) || ((own = attribute_of(one, L"name")) && !lstrcmpiW(own, name));
}

/* The one node of a name, or a list of all of that name. */
static BOOL find_called(object *self, const WCHAR *name, int which, VARIANT *out)
{
	const int length = collection_length(self);
	node **const found = allocate((length + 1) * sizeof *found);
	int index, count = 0;
	if (!found)
		return FALSE;
	for (index = 0; index < length; ++index) {
		node *const one = collection_item(self, index);
		if (one && is_called(one, name))
			found[count++] = one;
	}
	if (which >= 0)
		give_node(out, which < count ? found[which] : NULL);
	else if (count == 1)
		give_node(out, found[0]);
	else if (count)
		give_nodes(out, found, count);
	release_memory(found);
	return count != 0;
}
