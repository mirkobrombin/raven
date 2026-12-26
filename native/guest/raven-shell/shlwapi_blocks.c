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

/* A block of nothing but its header is not written. */
HRESULT WINAPI SHWriteDataBlockList(IStream *stream, DATABLOCK_HEADER *list)
{
	static const DWORD end = 0;
	for (DATABLOCK_HEADER *at = list; at && at->cbSize; at = NEXT(at)) {
		const DATABLOCK_HEADER *const block = inside(at);
		const HRESULT status = block->cbSize > sizeof *block ? put(stream, block, block->cbSize) : S_OK;
		if (FAILED(status))
			return status;
	}
	return put(stream, &end, sizeof end);
}

/* The blocks read before an error stay in the list. A size no block has is not of this list: the stream is left before it. */
HRESULT WINAPI SHReadDataBlockList(IStream *stream, DATABLOCK_HEADER **list)
{
	LocalFree(*list);
	*list = NULL;
	for (;;) {
		DWORD size = 0;
		ULONG done = 0;
		HRESULT status = IStream_Read(stream, &size, sizeof size, &done);
		if (FAILED(status))
			return status;
		if (done != sizeof size)
			return S_FALSE;
		if (size < sizeof(DATABLOCK_HEADER))
			return S_OK;
		if (size > LARGEST_READ) {
			LARGE_INTEGER move = {{0}};
			ULARGE_INTEGER position;
			status = IStream_Seek(stream, move, STREAM_SEEK_CUR, &position);
			if (FAILED(status))
				return status;
			move.QuadPart = (LONGLONG)position.QuadPart - (LONGLONG)sizeof size;
			return IStream_Seek(stream, move, STREAM_SEEK_SET, NULL);
		}
		DATABLOCK_HEADER *const block = LocalAlloc(LPTR, size);
		if (!block)
			return E_OUTOFMEMORY;
		block->cbSize = size;
		status = IStream_Read(stream, &block->dwSignature, size - sizeof size, &done);
		if (SUCCEEDED(status) && done == size - sizeof size)
			SHAddDataBlock(list, block);
		LocalFree(block);
		if (FAILED(status))
			return status;
		if (done != size - sizeof size)
			return S_FALSE;
	}
}

/* --- Arrays that grow, which programs reach by number. The array says itself how large an item is and by how many items it grows. --- */

typedef struct {
	DWORD count;
	BYTE *items;
	DWORD room;
	BYTE step, size;
	BYTE owned;
} growing_array;

/* Setting an array up is gone from the library: it leaves the array alone and fails. */
BOOL WINAPI FDSA_Initialize(DWORD size, DWORD step, growing_array *array, void *items, DWORD room) { return FALSE; }

BOOL WINAPI FDSA_Destroy(growing_array *array)
{
	if (array->owned) {
		LocalFree(array->items);
		array->items = NULL;
		array->owned = FALSE;
	}
	return TRUE;
}

/* The place the item got, or -1. */
DWORD WINAPI FDSA_InsertItem(growing_array *array, DWORD at, const void *item)
{
	const DWORD size = array->size;
	if (array->count >= array->room) {
		const DWORD room = array->room + max(array->step, 1);
		BYTE *const grown = LocalAlloc(LPTR, (SIZE_T)room * size);
		if (!grown)
			return (DWORD)-1;
		CopyMemory(grown, array->items, (SIZE_T)array->count * size);
		if (array->owned)
			LocalFree(array->items);
		array->items = grown;
		array->room = room;
		array->owned = TRUE;
	}
	at = min(at, array->count);
	MoveMemory(array->items + (SIZE_T)(at + 1) * size, array->items + (SIZE_T)at * size, (SIZE_T)(array->count - at) * size);
	CopyMemory(array->items + (SIZE_T)at * size, item, size);
	++array->count;
	return at;
}

BOOL WINAPI FDSA_DeleteItem(growing_array *array, DWORD at)
{
	const DWORD size = array->size;
	if (at >= array->count)
		return FALSE;
	--array->count;
	MoveMemory(array->items + (SIZE_T)at * size, array->items + (SIZE_T)(at + 1) * size, (SIZE_T)(array->count - at) * size);
	return TRUE;
}
