/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "raven_rtl.h"

/* LocalAlloc, GlobalAlloc and the functions on their blocks, run in the guest over the process heap as Windows runs them in user mode. A fixed block
 * is a heap block. A movable block (LMEM_MOVEABLE, GMEM_MOVEABLE) keeps its handle for life, and the handle is the address its first block started at:
 * what reads a handle as a pointer keeps working until the block first moves, and the first block then stays behind as the handle's anchor. The two
 * tables below hold the movable handles with their current blocks, and the moved blocks with their handles; a program without movable blocks never
 * takes their lock. The runtime's own blocks for a program (message buffers, FormatMessage) come from here too, through the Raven* functions. */

#define LAST_ERROR (*(volatile ULONG *)((PUCHAR)NtCurrentTeb() + 0x68))
#define LOCAL_MOVEABLE 0x2u
#define LOCAL_ZEROINIT 0x40u
#define LOCAL_MODIFY 0x80u

static address_map movable_blocks, moved_blocks;
static PVOID tables_lock;
static volatile LONG movable_count;

static void lock_tables(void)
{
	RavenAcquireSRWLockExclusive((PRTL_SRWLOCK)&tables_lock);
}

static void unlock_tables(void)
{
	__atomic_store_n(&movable_count, (LONG)movable_blocks.live, __ATOMIC_RELEASE);
	RavenReleaseSRWLockExclusive((PRTL_SRWLOCK)&tables_lock);
}

static BOOLEAN any_movable(void)
{
	return __atomic_load_n(&movable_count, __ATOMIC_ACQUIRE) != 0;
}

/* The block a handle stands for, and the handle of a block; anything else maps to itself. The caller holds the lock. */
static ULONG_PTR data_locked(ULONG_PTR handle)
{
	address_slot *item = address_map_find(&movable_blocks, handle);
	return item ? item->value : handle;
}

static ULONG_PTR handle_locked(ULONG_PTR block)
{
	address_slot *item = address_map_find(&moved_blocks, block);
	return item ? item->value : block;
}

/* A program may free a block with HeapFree, which these tables never see: what they still hold of a block at an address the heap gives out again
 * belongs to nothing now. */
static void forget_locked(ULONG_PTR address)
{
	address_slot *moved = address_map_find(&moved_blocks, address);
	if (moved) {
		address_map_drop(&movable_blocks, moved->value);
		address_map_drop(&moved_blocks, address);
	}
	address_slot *handle = address_map_find(&movable_blocks, address);
	if (handle) {
		address_map_drop(&moved_blocks, handle->value);
		address_map_drop(&movable_blocks, address);
	}
}

static ULONG_PTR data_of(ULONG_PTR handle)
{
	if (!any_movable())
		return handle;
	lock_tables();
	ULONG_PTR block = data_locked(handle);
	unlock_tables();
	return block;
}

static BOOLEAN is_movable(ULONG_PTR handle)
{
	if (!any_movable())
		return FALSE;
	lock_tables();
	BOOLEAN found = address_map_find(&movable_blocks, handle) != NULL;
	unlock_tables();
	return found;
}

static PVOID allocate(ULONG flags, SIZE_T size)
{
	PVOID block = RtlAllocateHeap(PEB_PROCESS_HEAP, flags & LOCAL_ZEROINIT ? HEAP_ZERO_MEMORY : 0, size);
	if (!block)
		return NULL;
	if (any_movable() || flags & LOCAL_MOVEABLE) {
		lock_tables();
		forget_locked((ULONG_PTR)block);
		BOOLEAN kept = !(flags & LOCAL_MOVEABLE) || address_map_put(&movable_blocks, (ULONG_PTR)block, (ULONG_PTR)block, TRUE);
		unlock_tables();
		if (!kept) {
			RtlFreeHeap(PEB_PROCESS_HEAP, 0, block);
			return NULL;
		}
	}
	return block;
}

/* Frees a block or a handle with its blocks; a moved block given for its handle frees the handle. */
static BOOLEAN release(ULONG_PTR address)
{
	ULONG_PTR block = address;
	if (any_movable()) {
		lock_tables();
		block = handle_locked(address);
		address_slot *item = address_map_find(&movable_blocks, block);
		if (item) {
			ULONG_PTR current = item->value;
			address_map_drop(&movable_blocks, block);
			if (current != block) {
				address_map_drop(&moved_blocks, current);
				RtlFreeHeap(PEB_PROCESS_HEAP, 0, (PVOID)current);
			}
		}
		unlock_tables();
	}
	return RtlFreeHeap(PEB_PROCESS_HEAP, 0, (PVOID)block);
}

static SIZE_T size_of(ULONG_PTR block)
{
	return RtlSizeHeap(PEB_PROCESS_HEAP, 0, (PVOID)block);
}

HLOCAL WINAPI RavenLocalAlloc(UINT flags, SIZE_T size)
{
	PVOID block = allocate(flags, size);
	if (!block)
		LAST_ERROR = ERROR_NOT_ENOUGH_MEMORY;
	return block;
}

HLOCAL WINAPI RavenLocalFree(HLOCAL handle)
{
	if (handle && !release((ULONG_PTR)handle)) {
		LAST_ERROR = ERROR_INVALID_HANDLE;
		return handle;
	}
	return NULL;
}

/* A movable block without bytes is what Windows calls discarded: it has a handle, and nothing to lock. */
LPVOID WINAPI RavenLocalLock(HLOCAL handle)
{
	ULONG_PTR block = data_of((ULONG_PTR)handle);
	SIZE_T size = size_of(block);
	if (size == (SIZE_T)-1) {
		LAST_ERROR = ERROR_INVALID_HANDLE;
		return NULL;
	}
	if (!size && is_movable((ULONG_PTR)handle)) {
		LAST_ERROR = ERROR_DISCARDED;
		return NULL;
	}
	return (LPVOID)block;
}

BOOL WINAPI RavenLocalUnlock(HLOCAL handle)
{
	(void)handle;
	LAST_ERROR = NO_ERROR;
	return FALSE;
}

SIZE_T WINAPI RavenLocalSize(HLOCAL handle)
{
	SIZE_T size = size_of(data_of((ULONG_PTR)handle));
	if (size == (SIZE_T)-1) {
		LAST_ERROR = ERROR_INVALID_HANDLE;
		return 0;
	}
	return size;
}

HLOCAL WINAPI RavenLocalHandle(LPCVOID block)
{
	if (size_of((ULONG_PTR)block) == (SIZE_T)-1) {
		LAST_ERROR = ERROR_INVALID_HANDLE;
		return NULL;
	}
	if (!any_movable())
		return (HLOCAL)block;
	lock_tables();
	ULONG_PTR handle = handle_locked((ULONG_PTR)block);
	unlock_tables();
	return (HLOCAL)handle;
}

/* A new block takes the bytes the old one had, up to the new size. A movable handle keeps its value and leads to the new block; a fixed block is
 * replaced. LMEM_MODIFY changes what kind of block this is, not its bytes. */
HLOCAL WINAPI RavenLocalReAlloc(HLOCAL handle, SIZE_T size, UINT flags)
{
	ULONG_PTR block = data_of((ULONG_PTR)handle);
	SIZE_T old = size_of(block);
	if (old == (SIZE_T)-1) {
		LAST_ERROR = ERROR_INVALID_HANDLE;
		return NULL;
	}
	if (flags & LOCAL_MODIFY) {
		if (flags & LOCAL_MOVEABLE) {
			lock_tables();
			BOOLEAN kept = address_map_put(&movable_blocks, (ULONG_PTR)handle, (ULONG_PTR)handle, FALSE);
			unlock_tables();
			if (!kept) {
				LAST_ERROR = ERROR_NOT_ENOUGH_MEMORY;
				return NULL;
			}
		}
		return handle;
	}
	PVOID moved = allocate(flags & LOCAL_ZEROINIT, size);
	if (!moved) {
		LAST_ERROR = ERROR_NOT_ENOUGH_MEMORY;
		return NULL;
	}
	RtlCopyMemory(moved, (PVOID)block, old < size ? old : size);
	if (any_movable()) {
		lock_tables();
		address_slot *item = address_map_find(&movable_blocks, (ULONG_PTR)handle);
		if (item && address_map_put(&moved_blocks, (ULONG_PTR)moved, (ULONG_PTR)handle, TRUE)) {
			ULONG_PTR current = item->value;
			item->value = (ULONG_PTR)moved;
			if (current != (ULONG_PTR)handle) {
				address_map_drop(&moved_blocks, current);
				RtlFreeHeap(PEB_PROCESS_HEAP, 0, (PVOID)current);
			}
			unlock_tables();
			return handle;
		}
		unlock_tables();
		if (item) {
			RtlFreeHeap(PEB_PROCESS_HEAP, 0, moved);
			LAST_ERROR = ERROR_NOT_ENOUGH_MEMORY;
			return NULL;
		}
	}
	release((ULONG_PTR)handle);
	return moved;
}

/* ---- for the runtime, which hands a program blocks it frees with LocalFree and reads the blocks of handles a program gives it; none of these
   touches the thread's last error ---- */
PVOID WINAPI RavenLocalBlock(UINT flags, SIZE_T size)
{
	return allocate(flags, size);
}

BOOLEAN WINAPI RavenLocalRelease(HLOCAL handle)
{
	return release((ULONG_PTR)handle);
}

/* The usable size of what a handle or block stands for, or (SIZE_T)-1 when it is neither. */
SIZE_T WINAPI RavenLocalBlockSize(HLOCAL handle)
{
	return size_of(data_of((ULONG_PTR)handle));
}

PVOID WINAPI RavenLocalData(HLOCAL handle)
{
	return (PVOID)data_of((ULONG_PTR)handle);
}
