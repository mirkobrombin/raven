/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "raven_rtl.h"

/* The splay generic tables, laid out as the Windows DDK documents RTL_GENERIC_TABLE. Each element follows its RTL_SPLAY_LINKS node and
 * the LIST_ENTRY that keeps it in insertion order; the root's parent is the root itself, as the DDK's splay macros expect. An element
 * looked up, inserted or enumerated with splaying moves to the root, so what is used often is found quickly. */

#define HEADER (sizeof(RTL_SPLAY_LINKS) + sizeof(LIST_ENTRY))
#define LIST_OF(node) ((PLIST_ENTRY)((PRTL_SPLAY_LINKS)(node) + 1))
#define DATA_OF(node) ((PVOID)((PCHAR)(node) + HEADER))
#define NODE_OF_LIST(entry) ((PRTL_SPLAY_LINKS)(entry) - 1)

static BOOLEAN is_root(PRTL_SPLAY_LINKS node) { return node->Parent == node; }

/* Puts `node` where `old_node` hangs from its parent, or at the root. */
static void hang(PRTL_GENERIC_TABLE table, PRTL_SPLAY_LINKS old_node, PRTL_SPLAY_LINKS node)
{
	if (is_root(old_node)) {
		table->TableRoot = node;
		if (node)
			node->Parent = node;
		return;
	}
	PRTL_SPLAY_LINKS parent = old_node->Parent;
	if (parent->LeftChild == old_node)
		parent->LeftChild = node;
	else
		parent->RightChild = node;
	if (node)
		node->Parent = parent;
}

/* Turns `node` above its parent, keeping the order of the tree. */
static void rotate_up(PRTL_GENERIC_TABLE table, PRTL_SPLAY_LINKS node)
{
	PRTL_SPLAY_LINKS parent = node->Parent;
	hang(table, parent, node);
	if (parent->LeftChild == node) {
		parent->LeftChild = node->RightChild;
		if (node->RightChild)
			node->RightChild->Parent = parent;
		node->RightChild = parent;
	} else {
		parent->RightChild = node->LeftChild;
		if (node->LeftChild)
			node->LeftChild->Parent = parent;
		node->LeftChild = parent;
	}
	parent->Parent = node;
}

static void splay(PRTL_GENERIC_TABLE table, PRTL_SPLAY_LINKS node)
{
	while (!is_root(node)) {
		PRTL_SPLAY_LINKS parent = node->Parent;
		if (!is_root(parent)) {
			const BOOLEAN straight = (parent->LeftChild == node) == (parent->Parent->LeftChild == parent);
			rotate_up(table, straight ? parent : node);
		}
		rotate_up(table, node);
	}
}

/* Walks to the element with the key, or to the node under which it would go and the side, as *order tells. */
static PRTL_SPLAY_LINKS find(PRTL_GENERIC_TABLE table, PVOID key, RTL_GENERIC_COMPARE_RESULTS *order)
{
	PRTL_SPLAY_LINKS node = table->TableRoot;
