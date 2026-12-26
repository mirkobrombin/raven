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

/* The node goes down to the side given, and its other child comes up. */
static void turn(tree *self, node *own, UINT side)
{
	node *const other = own->children[!side], *const parent = parent_of(own);
	put_below(self, parent, side_of(parent, own), other);
	own->children[!side] = other->children[side];
	if (own->children[!side])
		set_parent(own->children[!side], own);
	other->children[side] = own;
	set_parent(own, other);
}

static void add_below(tree *self, node *parent, BOOLEAN right, node *own, UINT mark)
{
	own->children[0] = own->children[1] = NULL;
	own->parent = mark;
	put_below(self, parent, right != 0, own);
}

/* Takes a node out; the one that follows it on the side given comes in its place when it has both children. The answer is the parent of the place
 * that was left, with its side and the mark that went away. */
static node *remove_from(tree *self, node *own, UINT side, UINT *left_side, UINT *mark)
{
	node *const parent = parent_of(own);
	const UINT own_side = side_of(parent, own);
	if (!own->children[0] || !own->children[1]) {
		*mark = mark_of(own);
		*left_side = own_side;
		put_below(self, parent, own_side, own->children[0] ? own->children[0] : own->children[1]);
		return parent;
	}
	node *next = own->children[side];
	while (next->children[!side])
		next = next->children[!side];
	node *from = parent_of(next);
	*mark = mark_of(next);
	*left_side = from == own ? side : !side;
	put_below(self, from, *left_side, next->children[side]);
	if (from == own)
		from = next;
	next->parent = own->parent;
	put_below(self, parent, own_side, next);
	for (UINT index = 0; index < 2; ++index)
		put_below(self, next, index, own->children[index]);
	return from;
}

NATIVE(void) RtlRbInsertNodeEx(tree *self, node *parent, BOOLEAN right, node *own)
{
	add_below(self, parent, right, own, RED);
	if (!parent || (parent == self->least && !right))
		self->least = own;
	for (; (parent = parent_of(own)) && mark_of(parent) == RED;) {
		node *const above = parent_of(parent);
		const UINT side = side_of(above, parent);
		if (mark_of(above->children[!side]) == RED) {
			set_mark(parent, BLACK);
			set_mark(above->children[!side], BLACK);
			set_mark(above, RED);
			own = above;
			continue;
		}
		if (parent->children[!side] == own) {
			turn(self, parent, side);
			parent = own;
		}
		set_mark(parent, BLACK);
		set_mark(above, RED);
		turn(self, above, !side);
		break;
	}
	set_mark(self->root, BLACK);
}

NATIVE(void) RtlRbRemoveNode(tree *self, node *own)
{
	UINT side, mark;
	if (self->least == own) {
		/* What follows the least node: the first on its right, which has no left child, or its parent. */
		node *next = own->children[1];
		while (next && next->children[0])
			next = next->children[0];
		self->least = next ? next : parent_of(own);
	}
	node *parent = remove_from(self, own, 1, &side, &mark);
	if (mark == RED)
		return;
	node *at = parent ? parent->children[side] : self->root;
	while (parent && mark_of(at) == BLACK) {
		node *beside = parent->children[!side];
		if (mark_of(beside) == RED) {
			set_mark(beside, BLACK);
			set_mark(parent, RED);
			turn(self, parent, side);
			beside = parent->children[!side];
		}
		if (mark_of(beside->children[0]) == BLACK && mark_of(beside->children[1]) == BLACK) {
			set_mark(beside, RED);
			at = parent;
			parent = parent_of(at);
			side = side_of(parent, at);
			continue;
		}
		if (mark_of(beside->children[!side]) == BLACK) {
			set_mark(beside->children[side], BLACK);
			set_mark(beside, RED);
			turn(self, beside, !side);
			beside = parent->children[!side];
		}
		set_mark(beside, mark_of(parent));
		set_mark(parent, BLACK);
		set_mark(beside->children[!side], BLACK);
		turn(self, parent, side);
		at = self->root;
		break;
	}
	if (at)
		set_mark(at, BLACK);
}

/* Which of two marks says that a side is the higher one. */
static UINT heavy(UINT side) { return side ? RIGHT_HEAVY : LEFT_HEAVY; }

/* A node whose higher child leans the other way: that one's inner child comes up two levels. */
static void turn_twice(tree *self, node *top, UINT side)
{
	node *const child = top->children[side], *const inner = child->children[!side];
	const UINT leaned = mark_of(inner);
	turn(self, child, side);
	turn(self, top, !side);
	set_mark(top, leaned == heavy(side) ? heavy(!side) : EVEN);
	set_mark(child, leaned == heavy(!side) ? heavy(side) : EVEN);
	set_mark(inner, EVEN);
}

NATIVE(void) RtlAvlInsertNodeEx(tree *self, node *parent, BOOLEAN right, node *own)
{
	add_below(self, parent, right, own, EVEN);
	for (; parent; own = parent, parent = parent_of(own)) {
		const UINT side = side_of(parent, own), mark = mark_of(parent);
		if (mark == EVEN) {
			set_mark(parent, heavy(side));
			continue;
		}
		if (mark == heavy(!side))
			set_mark(parent, EVEN);
		else if (mark_of(own) == heavy(side)) {
			turn(self, parent, !side);
			set_mark(parent, EVEN);
			set_mark(own, EVEN);
		} else
			turn_twice(self, parent, side);
		return;
	}
}

NATIVE(void) RtlAvlRemoveNode(tree *self, node *own)
{
	UINT side, mark;
	node *parent = remove_from(self, own, mark_of(own) != LEFT_HEAVY, &side, &mark);
	while (parent) {
		node *const above = parent_of(parent);
		const UINT above_side = side_of(above, parent);
		if (mark_of(parent) == EVEN) {
			set_mark(parent, heavy(!side));
			return;
		}
		if (mark_of(parent) == heavy(side))
			set_mark(parent, EVEN);
		else {
			node *const beside = parent->children[!side];
			if (mark_of(beside) == heavy(side))
				turn_twice(self, parent, !side);
			else {
				const BOOL was_even = mark_of(beside) == EVEN;
				turn(self, parent, side);
				set_mark(parent, was_even ? heavy(!side) : EVEN);
				set_mark(beside, was_even ? heavy(side) : EVEN);
				/* The subtree is as high as before. */
				if (was_even)
					return;
			}
		}
		parent = above;
		side = above_side;
	}
}
