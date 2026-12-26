/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The trees, bitmaps, sums and extended processor contexts that ntdll.dll keeps for the programs that call it themselves. */
#include <windows.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "native_structures_answers.inc"
#endif

typedef LONG NTSTATUS;
static HMODULE library;
#define NATIVE(result, name, arguments) result (NTAPI *const name) arguments = (void *)GetProcAddress(library, #name)
#define HAS(name) (name ? TRUE : (note("no " #name "\n"), FALSE))

static UINT random_state = 12345;
static UINT any(UINT limit)
{
	random_state = random_state * 1103515245 + 12345;
	return (random_state >> 16) % limit;
}

enum { NODES = 64 };

/* Splay trees: a root is its own parent. */
typedef struct links { struct links *parent, *left, *right; } links;
static links nodes[NODES];
static int number(const links *node) { return node ? (int)(node - nodes) : -1; }
static UINT shape(const links *node, UINT sum)
{
	sum = (sum ^ (UINT)(number(node) + 1)) * 16777619u;
	if (!node)
		return sum;
	sum = (sum ^ (UINT)number(node->parent)) * 16777619u;
	return shape(node->right, shape(node->left, sum));
}

static links *add(links *root, int index)
{
	links *const node = &nodes[index];
	node->left = node->right = NULL;
	if (!root)
		return node->parent = node;
	links *at = root;
	for (;;) {
		links **const next = node < at ? &at->left : &at->right;
		if (!*next) {
			*next = node;
			node->parent = at;
			return root;
		}
		at = *next;
	}
}

static void splay_trees(void)
{
	NATIVE(links *, RtlSplay, (links *));
	NATIVE(links *, RtlDelete, (links *));
	NATIVE(void, RtlDeleteNoSplay, (links *, links **));
	NATIVE(links *, RtlSubtreeSuccessor, (links *));
	NATIVE(links *, RtlSubtreePredecessor, (links *));
	NATIVE(links *, RtlRealSuccessor, (links *));
	NATIVE(links *, RtlRealPredecessor, (links *));
	if (!HAS(RtlSplay) || !HAS(RtlDelete) || !HAS(RtlDeleteNoSplay) || !HAS(RtlSubtreeSuccessor) || !HAS(RtlSubtreePredecessor) || !HAS(RtlRealSuccessor) || !HAS(RtlRealPredecessor))
		return;
	for (int kind = 0; kind < 2; ++kind) {
		links *root = NULL;
		BOOL in[NODES] = {0};
		for (int step = 0; step < 400; ++step) {
			const int index = (int)any(NODES);
			if (!in[index]) {
				root = add(root, index);
				if (kind == 0)
					root = RtlSplay(&nodes[index]);
			} else if (any(3)) {
				root = RtlSplay(&nodes[index]);
				in[index] = FALSE;
			} else if (kind == 0) {
				root = RtlDelete(&nodes[index]);
			} else {
				RtlDeleteNoSplay(&nodes[index], &root);
			}
			in[index] = !in[index];
			note("splay %d", kind);
			note(" %d", step);
			note(": %d", index);
			note(" root %d", number(root));
			note(" %x", shape(root, 2166136261u));
			note("\n");
		}
		for (int index = 0; index < NODES; ++index)
			if (in[index])
				{
					note("around %d", index);
					note(": %d", number(RtlSubtreePredecessor(&nodes[index])));
					note(" %d", number(RtlSubtreeSuccessor(&nodes[index])));
					note(" %d", number(RtlRealPredecessor(&nodes[index])));
					note(" %d", number(RtlRealSuccessor(&nodes[index])));
					note("\n");
				}
	}
}

/* Red and black trees: the color is the lowest bit of the parent. */
typedef struct balanced { struct balanced *children[2]; ULONG_PTR parent; } balanced;
typedef struct { balanced *root, *least; } balanced_tree;
static balanced leaves[NODES];
static int leaf(ULONG_PTR value) { balanced *const node = (balanced *)(value & ~(ULONG_PTR)3); return node ? (int)(node - leaves) : -1; }
static UINT balanced_shape(const balanced *node, UINT sum)
{
	sum = (sum ^ (UINT)(leaf((ULONG_PTR)node) + 1)) * 16777619u;
	if (!node)
		return sum;
	sum = (sum ^ (UINT)leaf(node->parent)) * 16777619u;
	sum = (sum ^ (UINT)(node->parent & 3)) * 16777619u;
	return balanced_shape(node->children[1], balanced_shape(node->children[0], sum));
}
