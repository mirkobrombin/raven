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

/* Puts a node of the subtree under `node` in its place, and takes that node out. The answer is where the tree changed: the parent of the place that
 * was left, or the new root itself when there is none, which `rooted` tells. */
static links *take_out(links *node, links **root, BOOL *rooted)
{
	if (node->left && node->right) {
		links *const other = RtlSubtreePredecessor(node), old = *other;
		const BOOL below = old.parent == node;
		*other = *node;
		if (node->parent == node) {
			other->parent = other;
			if (root)
				*root = other;
		} else if (node->parent->left == node)
			node->parent->left = other;
		else
			node->parent->right = other;
		other->right->parent = other;
		if (below)
			other->left = node;
		else {
			other->left->parent = other;
			old.parent->right = node;
		}
		*node = old;
		if (below)
			node->parent = other;
		if (node->left)
			node->left->parent = node;
	}
	links *const child = node->left ? node->left : node->right, *const parent = node->parent;
	*rooted = parent == node;
	if (*rooted) {
		if (child)
			child->parent = child;
		if (root)
			*root = child;
		return child;
	}
	if (parent->left == node)
		parent->left = child;
	else
		parent->right = child;
	if (child)
		child->parent = parent;
	return parent;
}

NATIVE(links *) RtlDelete(links *node)
{
	BOOL rooted;
	links *const changed = take_out(node, NULL, &rooted);
	return rooted ? changed : RtlSplay(changed);
}

NATIVE(void) RtlDeleteNoSplay(links *node, links **root)
{
	BOOL rooted;
	take_out(node, root, &rooted);
}

/* The two balanced trees share their nodes: the lowest two bits of the parent hold the balance. */
typedef struct node {
	struct node *children[2];
	ULONG_PTR parent;
} node;

typedef struct {
	node *root, *least;        /* only the red and black trees keep the least */
} tree;

enum { BLACK = 0, RED = 1, EVEN = 0, RIGHT_HEAVY = 1, LEFT_HEAVY = 3, MARKS = 3 };

static node *parent_of(const node *own) { return (node *)(own->parent & ~(ULONG_PTR)MARKS); }
static UINT mark_of(const node *own) { return own ? own->parent & MARKS : BLACK; }
static void set_mark(node *own, UINT mark) { own->parent = (own->parent & ~(ULONG_PTR)MARKS) | mark; }
static void set_parent(node *own, node *parent) { own->parent = (ULONG_PTR)parent | (own->parent & MARKS); }
static UINT side_of(const node *parent, const node *own) { return parent && parent->children[1] == own; }

static void put_below(tree *self, node *parent, UINT side, node *own)
{
	if (parent)
		parent->children[side] = own;
	else
		self->root = own;
	if (own)
		set_parent(own, parent);
}
