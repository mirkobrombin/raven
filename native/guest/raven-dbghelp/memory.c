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

void to_wide(WCHAR *to, int room, const char *from)
{
	if (!MultiByteToWideChar(CP_ACP, 0, from, -1, to, room))
		to[room - 1] = 0;
}

void to_ansi(char *to, int room, const WCHAR *from)
{
	if (!WideCharToMultiByte(CP_ACP, 0, from, -1, to, room, NULL, NULL))
		to[room - 1] = 0;
}

WCHAR *wide_copy(const char *text)
{
	const int length = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
	WCHAR *copy = grab((SIZE_T)length * 2);
	if (copy)
		MultiByteToWideChar(CP_ACP, 0, text, -1, copy, length);
	return copy;
}

const WCHAR *file_part(const WCHAR *path)
{
	const WCHAR *name = path;
	for (; *path; ++path)
		if (*path == '\\' || *path == '/' || *path == ':')
			name = path + 1;
	return name;
}

/* A file as memory, by its path or by a handle the caller has. */
BYTE *map_file(const WCHAR *path, HANDLE file, DWORD *size)
{
	const BOOL own = !file || file == INVALID_HANDLE_VALUE;
	BYTE *view = NULL;
	if (own)
		file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return NULL;
	*size = GetFileSize(file, NULL);
	const HANDLE mapping = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
	if (mapping) {
		view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
		CloseHandle(mapping);
	}
	if (own)
		CloseHandle(file);
	return view;
}

static void swap_items(char *left, char *right, size_t size)
{
	while (size--) {
		const char kept = *left;
		*left++ = *right;
		*right++ = kept;
	}
}

/* Heap sort: no more memory and no bad order. */
void sort_items(void *items, size_t count, size_t size, int (*compare)(const void *, const void *))
{
	char *const at = items;
	for (size_t start = count / 2, end = count; end > 1;) {
		if (start)
			--start;
		else
			swap_items(at, at + --end * size, size);
		for (size_t root = start, child; (child = root * 2 + 1) < end; root = child) {
			if (child + 1 < end && compare(at + child * size, at + (child + 1) * size) < 0)
				++child;
			if (compare(at + root * size, at + child * size) >= 0)
				break;
			swap_items(at + root * size, at + child * size, size);
		}
	}
}
