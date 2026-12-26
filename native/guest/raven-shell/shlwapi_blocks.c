/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: shlwapi's lists of data blocks, which shortcuts and settings keep in memory and in streams. A list is one piece of
 * LocalAlloc's memory: blocks that begin with their size and signature, and a size of zero after the last. A block whose size is not a
 * multiple of four lies in a container, a block of its own with the signature no other may have. */
#include "items.h"

enum { CONTAINER = ~0, LARGEST_READ = 0xffff };

#define NEXT(block) ((DATABLOCK_HEADER *)((BYTE *)(block) + (block)->cbSize))

static DATABLOCK_HEADER *inside(DATABLOCK_HEADER *block) { return block->dwSignature == (DWORD)CONTAINER ? block + 1 : block; }

static DWORD length_of(DATABLOCK_HEADER *list)
{
	DATABLOCK_HEADER *at = list;
	while (at && at->cbSize)
		at = NEXT(at);
	return (DWORD)((BYTE *)at - (BYTE *)list);
}

/* The block of the list that has the signature, itself or in it. */
static DATABLOCK_HEADER *outer_block(DATABLOCK_HEADER *list, DWORD signature)
{
	for (DATABLOCK_HEADER *at = list; at && at->cbSize; at = NEXT(at))
		if (at->dwSignature == signature || inside(at)->dwSignature == signature)
			return at;
	return NULL;
}

void *WINAPI SHFindDataBlock(DATABLOCK_HEADER *list, DWORD signature)
{
	DATABLOCK_HEADER *const found = outer_block(list, signature);
	return !found || found->dwSignature == signature ? found : inside(found);
}

BOOL WINAPI SHAddDataBlock(DATABLOCK_HEADER **list, const DATABLOCK_HEADER *block)
{
	const DWORD size = block->cbSize, even = (size + 3) & ~3u, whole = size == even ? size : even + sizeof *block;
	if (size < sizeof *block || block->dwSignature == (DWORD)CONTAINER || whole < size)
		return FALSE;
	const DWORD before = length_of(*list);
	const SIZE_T wanted = (SIZE_T)before + whole + sizeof(DWORD);
	DATABLOCK_HEADER *const grown = *list ? LocalReAlloc(*list, wanted, LMEM_MOVEABLE | LMEM_ZEROINIT) : LocalAlloc(LPTR, wanted);
	if (!grown)
		return FALSE;
	*list = grown;
	DATABLOCK_HEADER *at = (DATABLOCK_HEADER *)((BYTE *)grown + before);
	if (whole != size) {
		at->cbSize = whole;
		at->dwSignature = (DWORD)CONTAINER;
		++at;
	}
	CopyMemory(at, block, size);
	*(DWORD *)((BYTE *)grown + before + whole) = 0;
	return TRUE;
}

BOOL WINAPI SHRemoveDataBlock(DATABLOCK_HEADER **list, DWORD signature)
{
	DATABLOCK_HEADER *const gone = outer_block(*list, signature);
	if (!gone)
		return FALSE;
	const DWORD all = length_of(*list), size = gone->cbSize, before = (DWORD)((BYTE *)gone - (BYTE *)*list);
	if (all == size) {
		LocalFree(*list);
		*list = NULL;
		return TRUE;
	}
	MoveMemory(gone, (BYTE *)gone + size, all + sizeof(DWORD) - before - size);
	DATABLOCK_HEADER *const less = LocalReAlloc(*list, all + sizeof(DWORD) - size, LMEM_MOVEABLE);
	if (less)
		*list = less;
	return TRUE;
}

void WINAPI SHFreeDataBlockList(DATABLOCK_HEADER *list) { LocalFree(list); }

static HRESULT put(IStream *stream, const void *data, DWORD size)
{
	ULONG done = 0;
	const HRESULT status = IStream_Write(stream, data, size, &done);
	return FAILED(status) ? status : done == size ? S_OK : E_FAIL;
}
