/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* dxdiagn.dll: what the DirectX diagnostics tool knows of the machine, as a tree of containers with properties. Games ask it for the graphics
 * adapter, its memory and driver, and the version of DirectX. */
#ifndef RAVEN_DXDIAGN_H
#define RAVEN_DXDIAGN_H

#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <dxdiag.h>

typedef struct property {
	struct property *next;
	const WCHAR *name;
	VARIANT value;
} property;

/* A container, whose children it owns. The whole tree lives as long as any of its containers is held. */
typedef struct node {
	IDxDiagContainer iface;
	struct node *root, *children, *next;
	/* The holds on this container, and in the first one those on any of the tree. */
	LONG references, holds;
	property *properties;
	WCHAR name[40];
} node;

/* tree.c */
node *node_create(void);
node *node_child(node *parent, const WCHAR *name);
/* A child named by its place among its siblings. */
node *node_numbered(node *parent);
void node_free(node *self);
void put_text(node *self, const WCHAR *name, const WCHAR *text);
/* The same text in the user's language and in English. */
void put_both(node *self, const WCHAR *localized, const WCHAR *english, const WCHAR *text);
void put_number(node *self, const WCHAR *name, DWORD value);
void put_flag(node *self, const WCHAR *name, BOOL value);
void put_large(node *self, const WCHAR *name, ULONGLONG value);
/* gather.c and display.c: the branches of the tree. */
void gather(node *root);
void gather_displays(node *parent);

#endif
