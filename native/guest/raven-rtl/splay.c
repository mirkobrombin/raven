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
	while (node) {
		*order = table->CompareRoutine(table, key, DATA_OF(node));
		PRTL_SPLAY_LINKS next = *order == GenericEqual ? NULL : *order == GenericLessThan ? node->LeftChild : node->RightChild;
		if (!next)
			return node;
		node = next;
	}
	return NULL;
}

static PRTL_SPLAY_LINKS lowest(PRTL_SPLAY_LINKS node)
{
	while (node && node->LeftChild)
		node = node->LeftChild;
	return node;
}

static PRTL_SPLAY_LINKS next_in_order(PRTL_SPLAY_LINKS node)
{
	if (node->RightChild)
		return lowest(node->RightChild);
	while (!is_root(node) && node->Parent->RightChild == node)
		node = node->Parent;
	return is_root(node) ? NULL : node->Parent;
}

VOID NTAPI RtlInitializeGenericTable(PRTL_GENERIC_TABLE table, PRTL_GENERIC_COMPARE_ROUTINE compare, PRTL_GENERIC_ALLOCATE_ROUTINE allocate,
	PRTL_GENERIC_FREE_ROUTINE release, PVOID context)
{
	table->TableRoot = NULL;
	table->InsertOrderList.Flink = table->InsertOrderList.Blink = &table->InsertOrderList;
	table->OrderedPointer = &table->InsertOrderList;
	table->WhichOrderedElement = 0;
	table->NumberGenericTableElements = 0;
	table->CompareRoutine = compare;
	table->AllocateRoutine = allocate;
	table->FreeRoutine = release;
	table->TableContext = context;
}

/* An element already there is answered as it is; a new one is copied in, last in insertion order. Either goes to the root. */
PVOID NTAPI RtlInsertElementGenericTable(PRTL_GENERIC_TABLE table, PVOID buffer, ULONG size, PBOOLEAN new_element)
{
	RTL_GENERIC_COMPARE_RESULTS order = GenericEqual;
	PRTL_SPLAY_LINKS place = find(table, buffer, &order), node = place;
	if (!place || order != GenericEqual) {
		node = table->AllocateRoutine(table, (ULONG)(HEADER + size));
		if (!node)
			return NULL;
		node->LeftChild = node->RightChild = NULL;
		RtlCopyMemory(DATA_OF(node), buffer, size);
		if (!place) {
			table->TableRoot = node;
			node->Parent = node;
		} else {
			node->Parent = place;
			if (order == GenericLessThan)
				place->LeftChild = node;
			else
				place->RightChild = node;
		}
		PLIST_ENTRY entry = LIST_OF(node), tail = table->InsertOrderList.Blink;
		entry->Flink = &table->InsertOrderList;
		entry->Blink = tail;
		tail->Flink = entry;
		table->InsertOrderList.Blink = entry;
		table->NumberGenericTableElements++;
	}
	if (new_element)
		*new_element = node != place;
	splay(table, node);
	return DATA_OF(node);
}

PVOID NTAPI RtlLookupElementGenericTable(PRTL_GENERIC_TABLE table, PVOID buffer)
{
	RTL_GENERIC_COMPARE_RESULTS order = GenericLessThan;
	PRTL_SPLAY_LINKS node = find(table, buffer, &order);
	if (!node || order != GenericEqual)
		return NULL;
	splay(table, node);
	return DATA_OF(node);
}

BOOLEAN NTAPI RtlDeleteElementGenericTable(PRTL_GENERIC_TABLE table, PVOID buffer)
{
	RTL_GENERIC_COMPARE_RESULTS order = GenericLessThan;
	PRTL_SPLAY_LINKS node = find(table, buffer, &order);
	if (!node || order != GenericEqual)
		return FALSE;
	PRTL_SPLAY_LINKS left = node->LeftChild, right = node->RightChild;
	if (!left || !right) {
		hang(table, node, left ? left : right);
	} else {
		// The next element in order takes the place of the one leaving.
		PRTL_SPLAY_LINKS next = lowest(right);
		if (next->Parent != node) {
			hang(table, next, next->RightChild);
			next->RightChild = right;
			right->Parent = next;
		}
		hang(table, node, next);
		next->LeftChild = left;
		left->Parent = next;
	}
	PLIST_ENTRY entry = LIST_OF(node);
	entry->Blink->Flink = entry->Flink;
	entry->Flink->Blink = entry->Blink;
	table->OrderedPointer = &table->InsertOrderList;
	table->WhichOrderedElement = 0;
	table->NumberGenericTableElements--;
	table->FreeRoutine(table, node);
	return TRUE;
}

/* The elements in key order: the first after a restart, then the one after the last answered, which has gone to the root. */
PVOID NTAPI RtlEnumerateGenericTable(PRTL_GENERIC_TABLE table, BOOLEAN restart)
{
	if (!table->TableRoot)
		return NULL;
	PRTL_SPLAY_LINKS node = restart ? lowest(table->TableRoot) : next_in_order(table->TableRoot);
	if (!node)
		return NULL;
	splay(table, node);
	return DATA_OF(node);
}

/* The elements in key order without moving them: the restart key holds the last one answered. */
PVOID NTAPI RtlEnumerateGenericTableWithoutSplaying(PRTL_GENERIC_TABLE table, PVOID *restart_key)
{
	PRTL_SPLAY_LINKS node = *restart_key ? next_in_order(*restart_key) : lowest(table->TableRoot);
	*restart_key = node;
	return node ? DATA_OF(node) : NULL;
}

/* The element at an index of the insertion order, walked to from the one asked for last. */
PVOID NTAPI RtlGetElementGenericTable(PRTL_GENERIC_TABLE table, ULONG index)
{
	if (index >= table->NumberGenericTableElements)
		return NULL;
	ULONG at = table->WhichOrderedElement;
	PLIST_ENTRY entry = table->OrderedPointer;
	// Position 0 is the list head; element n sits at position n + 1.
	for (; at < index + 1; ++at)
		entry = entry->Flink;
	for (; at > index + 1; --at)
		entry = entry->Blink;
	table->OrderedPointer = entry;
	table->WhichOrderedElement = at;
	return DATA_OF(NODE_OF_LIST(entry));
}

ULONG NTAPI RtlNumberGenericTableElements(PRTL_GENERIC_TABLE table) { return table->NumberGenericTableElements; }

BOOLEAN NTAPI RtlIsGenericTableEmpty(PRTL_GENERIC_TABLE table) { return !table->TableRoot; }
