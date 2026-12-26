/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The lists of loaded libraries a process keeps in its environment block, as programs that look for a library without asking walk them, and what
 * those hear who asked to be told about libraries that come and go. */
#include <windows.h>
#include <stddef.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "loaded_libraries_answers.inc"
#endif

typedef struct {
	USHORT length, room;
	WCHAR *text;
} counted;

typedef struct {
	LIST_ENTRY load, memory, start;
	BYTE *base;
	void *entry;
	ULONG size;
	counted full, name;
	ULONG flags;
	USHORT count, tls;
	LIST_ENTRY hash;
	ULONG stamp;
	void *context, *lock, *node;
	LIST_ENTRY node_link;
	void *load_context, *parent, *back;
	void *base_tree[3], *map_tree[3];
	ULONG_PTR original;
	LARGE_INTEGER time;
	ULONG name_hash, reason, options, references;
} library;

typedef struct {
	ULONG length;
	BOOLEAN ready;
	void *handle;
	LIST_ENTRY load, memory, start;
	void *in_progress;
	BOOLEAN ending;
	void *ending_thread;
} loader;

typedef struct {
	ULONG flags;
	const counted *full, *name;
	void *base;
	ULONG size;
} notice;

typedef VOID (CALLBACK *listener)(ULONG, const notice *, void *);

static LONG (NTAPI *watch)(ULONG, listener, void *, void **);
static LONG (NTAPI *forget)(void *);
static loader *list;

static loader *own_loader(void)
{
#ifdef _WIN64
	return *(loader **)(__readgsqword(0x60) + 0x18);
#else
	return *(loader **)(__readfsdword(0x30) + 0x0c);
#endif
}

static BOOL same_name(const counted *name, const char *text)
{
	const int length = lstrlenA(text);
	if (name->length != length * 2)
		return FALSE;
	for (int at = 0; at < length; ++at)
		if ((name->text[at] | 32) != (text[at] | 32))
			return FALSE;
	return TRUE;
}

/* The place of a library in one of the lists, from 0, or -1. */
static int place(const LIST_ENTRY *head, SIZE_T member, const char *name)
{
	int at = 0;
	for (const LIST_ENTRY *link = head->Flink; link != head && at < 500; link = link->Flink, ++at)
		if (same_name(&((const library *)((const BYTE *)link - member))->name, name))
			return at;
	return -1;
}

static const library *named(const char *name)
{
	for (const LIST_ENTRY *link = list->load.Flink; link != &list->load; link = link->Flink)
		if (same_name(&((const library *)link)->name, name))
			return (const library *)link;
	return NULL;
}
