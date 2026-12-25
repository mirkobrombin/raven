/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven DirectX diagnostics: the containers, the provider that gives the first of them, and the class for COM. */
#include <initguid.h>
#include "dxdiagn.h"

static LONG objects;

/* ---- the tree ---- */

static IDxDiagContainerVtbl container_methods;

node *node_create(void)
{
	node *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (made) {
		made->iface.lpVtbl = &container_methods;
		made->root = made;
	}
	return made;
}

node *node_child(node *parent, const WCHAR *name)
{
	node *const made = parent ? node_create() : NULL;
	node **last = parent ? &parent->children : NULL;
	if (!made)
		return NULL;
	made->root = parent->root;
	lstrcpynW(made->name, name, ARRAYSIZE(made->name));
	while (*last)
		last = &(*last)->next;
	return *last = made;
}

node *node_numbered(node *parent)
{
	WCHAR name[12];
	int count = 0;
	const node *child;
	for (child = parent ? parent->children : NULL; child; child = child->next)
		++count;
	wsprintfW(name, L"%d", count);
	return node_child(parent, name);
}

void node_free(node *self)
{
	while (self->children) {
		node *const child = self->children;
		self->children = child->next;
		node_free(child);
	}
	while (self->properties) {
		property *const one = self->properties;
		self->properties = one->next;
		VariantClear(&one->value);
		HeapFree(GetProcessHeap(), 0, one);
	}
	HeapFree(GetProcessHeap(), 0, self);
}

static VARIANT *put(node *self, const WCHAR *name, VARTYPE type)
{
	property *const made = self ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made) : NULL;
	property **last = self ? &self->properties : NULL;
	if (!made)
		return NULL;
	made->name = name;
	made->value.vt = type;
	while (*last)
		last = &(*last)->next;
	*last = made;
	return &made->value;
}

void put_text(node *self, const WCHAR *name, const WCHAR *text)
{
	VARIANT *const value = put(self, name, VT_BSTR);
	if (value)
		value->bstrVal = SysAllocString(text);
}

void put_both(node *self, const WCHAR *localized, const WCHAR *english, const WCHAR *text)
{
	put_text(self, localized, text);
	put_text(self, english, text);
}

void put_number(node *self, const WCHAR *name, DWORD number)
{
	VARIANT *const value = put(self, name, VT_UI4);
	if (value)
		value->ulVal = number;
}
