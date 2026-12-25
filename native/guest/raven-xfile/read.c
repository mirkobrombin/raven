/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Reading of DirectX files: the text form, the one made of tokens, and both compressed. */
#include "xfile.h"

#include <stdlib.h>

struct x_block {
	struct x_block *next;
	__attribute__((aligned(16))) BYTE data[];
};

enum { DEEPEST = 200 };

/* ---- the file ---- */

void *x_alloc(x_file *file, size_t size)
{
	struct x_block *const block = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *block + size);
	if (!block)
		return NULL;
	block->next = file->blocks;
	file->blocks = block;
	return block->data;
}

/* The old array stays with the file: its sizes double, so all of them together are no more than the last one. */
static void *widened(x_file *file, void *old, UINT count, UINT *room, size_t size)
{
	if (count < *room)
		return old;
	const UINT wanted = *room ? *room * 2 : 8;
	void *const more = x_alloc(file, wanted * size);
	if (!more)
		return NULL;
	if (count)
		memcpy(more, old, count * size);
	*room = wanted;
	return more;
}

char *x_copy_text(x_file *file, const char *text, size_t length)
{
	char *const out = x_alloc(file, length + 1);
	if (out)
		memcpy(out, text, length);
	return out;
}

x_file *x_create(void)
{
	x_file *const file = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *file);
	if (file)
		file->references = 1;
	return file;
}

void x_add(x_file *file)
{
	InterlockedIncrement(&file->references);
}

void x_release(x_file *file)
{
	if (!file || InterlockedDecrement(&file->references))
		return;
	for (struct x_block *block = file->blocks, *next; block; block = next) {
		next = block->next;
		HeapFree(GetProcessHeap(), 0, block);
	}
	HeapFree(GetProcessHeap(), 0, file);
}

/* ---- templates ---- */

const x_template *x_template_by_id(const x_file *file, const GUID *id)
{
	for (UINT index = file->template_count; index--;)
		if (IsEqualGUID(&file->templates[index]->id, id))
			return file->templates[index];
	return NULL;
}

const x_template *x_template_by_name(const x_file *file, const char *name)
{
	for (UINT index = file->template_count; index--;)
		if (!lstrcmpiA(file->templates[index]->name, name))
			return file->templates[index];
	return NULL;
}
