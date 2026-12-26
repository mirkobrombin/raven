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
