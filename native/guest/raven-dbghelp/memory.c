/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"

void *grab(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }

void release(void *pointer)
{
	if (pointer)
		HeapFree(GetProcessHeap(), 0, pointer);
}

void *append(table *list, size_t size)
{
	if (list->count == list->room) {
		const DWORD room = list->room ? list->room * 2 : 64;
		void *larger = list->items ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, list->items, room * size) : grab(room * size);
		if (!larger)
			return NULL;
		list->items = larger;
		list->room = room;
	}
	return (char *)list->items + size * list->count++;
}

/* Memory that lives as long as the module it is kept for. */
void *keep(block **memory, size_t size)
{
	block *top = *memory;
	size = (size + 7) & ~(size_t)7;
	if (!top || top->size - top->used < size) {
		const size_t room = size > 65536 - sizeof(block) ? size : 65536 - sizeof(block);
		if (!(top = grab(sizeof *top + room)))
			return NULL;
		top->size = room;
		top->next = *memory;
		*memory = top;
	}
	top->used += size;
	return (char *)(top + 1) + top->used - size;
}

char *keep_text(block **memory, const char *text, size_t length)
{
	char *copy = keep(memory, length + 1);
	if (copy)
		memcpy(copy, text, length);
	return copy;
}

void drop_blocks(block **memory)
{
	while (*memory) {
		block *next = (*memory)->next;
		release(*memory);
		*memory = next;
	}
}

BOOL set_error(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

size_t length_of(const char *text) { return (size_t)lstrlenA(text); }

static char folded(char letter) { return letter >= 'A' && letter <= 'Z' ? (char)(letter + 32) : letter; }

int same_text(const char *left, const char *right, int sensitive)
{
	for (; sensitive ? *left == *right : folded(*left) == folded(*right); ++left, ++right)
		if (!*left)
			return 1;
	return 0;
}

/* Copies what fits with its end; returns the length of the whole. */
size_t copy_text(char *to, size_t room, const char *from)
{
	const size_t length = length_of(from), kept = !room ? 0 : length < room ? length : room - 1;
	memcpy(to, from, kept);
	if (room)
		to[kept] = 0;
	return length;
}

void copy_wide(WCHAR *to, size_t room, const WCHAR *from)
{
	size_t i = 0;
	for (; i + 1 < room && from[i]; ++i)
		to[i] = from[i];
	to[i] = 0;
}
