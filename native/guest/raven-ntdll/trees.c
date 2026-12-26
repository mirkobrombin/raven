/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the trees programs build of nodes of their own. Every step leaves the shape and the balance that it leaves on Windows. */
#include "ntdll_private.h"

/* Splay trees: whatever is asked for comes to the root, which is its own parent. */
typedef struct links {
	struct links *parent, *left, *right;
} links;

static void lift(links *node)
{
	links *const parent = node->parent, *const above = parent->parent;
	if (parent->left == node) {
		parent->left = node->right;
		if (parent->left)
			parent->left->parent = parent;
		node->right = parent;
	} else {
		parent->right = node->left;
		if (parent->right)
			parent->right->parent = parent;
		node->left = parent;
	}
	parent->parent = node;
	if (above == parent) {
		node->parent = node;
		return;
	}
	node->parent = above;
	if (above->left == parent)
		above->left = node;
	else
		above->right = node;
}

NATIVE(links *) RtlSplay(links *node)
{
	while (node->parent != node) {
		links *const parent = node->parent, *const above = parent->parent;
		if (above != parent)
			lift((above->left == parent) == (parent->left == node) ? parent : node);
		lift(node);
	}
	return node;
}

NATIVE(links *) RtlSubtreeSuccessor(links *node)
{
	for (node = node->right; node && node->left; node = node->left) {
	}
	return node;
}

NATIVE(links *) RtlSubtreePredecessor(links *node)
{
	for (node = node->left; node && node->right; node = node->right) {
	}
	return node;
}

NATIVE(links *) RtlRealSuccessor(links *node)
{
	if (node->right)
		return RtlSubtreeSuccessor(node);
	while (node->parent != node && node->parent->right == node)
		node = node->parent;
	return node->parent != node ? node->parent : NULL;
}

NATIVE(links *) RtlRealPredecessor(links *node)
{
	if (node->left)
		return RtlSubtreePredecessor(node);
	while (node->parent != node && node->parent->left == node)
		node = node->parent;
	return node->parent != node ? node->parent : NULL;
}
