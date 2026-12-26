/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "raven_rtl.h"

/* LocalAlloc, GlobalAlloc and the functions on their blocks, run in the guest over the process heap as Windows runs them in user mode. A fixed block
 * is a heap block. A movable block (LMEM_MOVEABLE, GMEM_MOVEABLE) keeps its handle for life, and the handle is the address its first block started at:
 * what reads a handle as a pointer keeps working until the block first moves, and the first block then stays behind as the handle's anchor. The two
 * tables below hold the movable handles with their current blocks and with their marks, and the moved blocks with their handles; a program without movable blocks never
 * takes their lock. The runtime's own blocks for a program (message buffers, FormatMessage) come from here too, through the Raven* functions. */

#define LAST_ERROR (*(volatile ULONG *)((PUCHAR)NtCurrentTeb() + 0x68))
#define LOCAL_MOVEABLE 0x2u
#define LOCAL_ZEROINIT 0x40u
#define LOCAL_MODIFY 0x80u

static address_map movable_blocks, moved_blocks, block_marks;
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
		address_map_drop(&block_marks, moved->value);
		address_map_drop(&moved_blocks, address);
	}
	address_slot *handle = address_map_find(&movable_blocks, address);
	if (handle) {
		address_map_drop(&moved_blocks, handle->value);
		address_map_drop(&movable_blocks, address);
		address_map_drop(&block_marks, address);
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

static PVOID allocate(ULONG flags, SIZE_T size)
{
	PVOID block = RtlAllocateHeap(PEB_PROCESS_HEAP, flags & LOCAL_ZEROINIT ? HEAP_ZERO_MEMORY : 0, size);
	if (!block)
		return NULL;
	if (any_movable() || flags & LOCAL_MOVEABLE) {
		lock_tables();
		forget_locked((ULONG_PTR)block);
		BOOLEAN kept = !(flags & LOCAL_MOVEABLE) || (address_map_put(&movable_blocks, (ULONG_PTR)block, (ULONG_PTR)block, TRUE) &&
			address_map_put(&block_marks, (ULONG_PTR)block, 0, TRUE));
		if (!kept)
			forget_locked((ULONG_PTR)block);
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
			address_map_drop(&block_marks, block);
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

/* What tells a call on the global heap from one on the local heap: the two differ in what they say of blocks without a handle. */
typedef enum { on_local, on_global } heap_side;

#define LOCAL_VALID 0x0f72u
#define LOCAL_DISCARDED 0x4000u
#define LOCAL_INVALID 0x8000u
#define GLOBAL_SHARED 0x2000u
#define ANY_DISCARDABLE 0x0f00u
#define MOST_LOCKS 0xffu

/* The marks of a movable block by its handle: how often it is locked in the low byte, and the flags it is told to have. */
static ULONG_PTR marks_from(heap_side side, UINT flags, ULONG_PTR shared)
{
	const ULONG_PTR discardable = side == on_global ? 0x100 : ANY_DISCARDABLE;
	return shared | (flags & discardable ? discardable : 0);
}

static HLOCAL allocate_block(heap_side side, UINT flags, SIZE_T size)
{
	if (side == on_local && flags & ~LOCAL_VALID) {
		LAST_ERROR = ERROR_INVALID_PARAMETER;
		return NULL;
	}
	/* A fixed block of the global heap has at least one byte. */
	PVOID block = allocate(flags, side == on_global && !size && !(flags & LOCAL_MOVEABLE) ? 1 : size);
	if (!block) {
		LAST_ERROR = ERROR_NOT_ENOUGH_MEMORY;
		return NULL;
	}
	const ULONG_PTR marks = marks_from(side, flags, side == on_global ? flags & GLOBAL_SHARED : 0);
	if (flags & LOCAL_MOVEABLE && marks) {
		lock_tables();
		address_slot *item = address_map_find(&block_marks, (ULONG_PTR)block);
		if (item)
			item->value = marks;
		unlock_tables();
	}
	return block;
}

HLOCAL WINAPI RavenLocalAlloc(UINT flags, SIZE_T size) { return allocate_block(on_local, flags, size); }
HLOCAL WINAPI RavenGlobalAlloc(UINT flags, SIZE_T size) { return allocate_block(on_global, flags, size); }

HLOCAL WINAPI RavenLocalFree(HLOCAL handle)
{
	if (handle && !release((ULONG_PTR)handle)) {
		LAST_ERROR = ERROR_INVALID_HANDLE;
		return handle;
	}
	return NULL;
}

/* A movable block without bytes is what Windows calls discarded: it has a handle, and nothing to lock. A count that is full stays so. */
LPVOID WINAPI RavenLocalLock(HLOCAL handle)
{
	if (!handle)
		return NULL;
	const ULONG_PTR block = data_of((ULONG_PTR)handle);
	const SIZE_T size = size_of(block);
	if (size == (SIZE_T)-1) {
		LAST_ERROR = ERROR_INVALID_HANDLE;
		return NULL;
	}
	if (!any_movable())
		return (LPVOID)block;
	lock_tables();
	address_slot *item = address_map_find(&block_marks, (ULONG_PTR)handle);
	if (item && size && (item->value & MOST_LOCKS) < MOST_LOCKS)
		++item->value;
	const BOOLEAN discarded = item && !size;
	unlock_tables();
	if (discarded) {
		LAST_ERROR = ERROR_DISCARDED;
		return NULL;
	}
	return (LPVOID)block;
}

/* TRUE while the block is still locked. A fixed one always is on the global heap, and never on the local one. */
static BOOL unlock_block(heap_side side, HLOCAL handle)
{
	ULONG_PTR left = 0;
	BOOLEAN movable = FALSE, held = FALSE;
	if (!handle) {
		LAST_ERROR = ERROR_NOT_LOCKED;
		return FALSE;
	}
	if (any_movable()) {
		lock_tables();
		address_slot *item = address_map_find(&block_marks, (ULONG_PTR)handle);
		movable = item != NULL;
		if (item && item->value & MOST_LOCKS) {
			held = TRUE;
			left = --item->value & MOST_LOCKS;
		}
		unlock_tables();
	}
	if (!movable && side == on_global)
		return TRUE;
	if (!held)
		LAST_ERROR = ERROR_NOT_LOCKED;
	else if (!left)
		LAST_ERROR = NO_ERROR;
	return left != 0;
}

BOOL WINAPI RavenLocalUnlock(HLOCAL handle) { return unlock_block(on_local, handle); }
BOOL WINAPI RavenGlobalUnlock(HLOCAL handle) { return unlock_block(on_global, handle); }

UINT WINAPI RavenLocalFlags(HLOCAL handle)
{
	const SIZE_T size = handle ? size_of(data_of((ULONG_PTR)handle)) : (SIZE_T)-1;
	if (size == (SIZE_T)-1) {
		LAST_ERROR = ERROR_INVALID_HANDLE;
		return LOCAL_INVALID;
	}
	if (!any_movable())
		return 0;
	lock_tables();
	const address_slot *item = address_map_find(&block_marks, (ULONG_PTR)handle);
	const UINT flags = item ? (UINT)item->value | (size ? 0 : LOCAL_DISCARDED) : 0;
	unlock_tables();
	return flags;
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

/* LMEM_MODIFY changes what a block is, not its bytes: whether a movable one may be discarded. A movable block never becomes fixed again; a fixed one
 * of the global heap becomes movable with a handle of its own, and one of the local heap stays what it is. */
static HLOCAL modify_block(heap_side side, HLOCAL handle, ULONG_PTR block, SIZE_T size, UINT flags)
{
	BOOLEAN movable = FALSE;
	if (any_movable()) {
		lock_tables();
		address_slot *item = address_map_find(&block_marks, (ULONG_PTR)handle);
		movable = item != NULL;
		if (item)
			item->value = marks_from(side, flags, item->value & (MOST_LOCKS | GLOBAL_SHARED));
		unlock_tables();
	}
	if (movable || side == on_local || !(flags & LOCAL_MOVEABLE))
		return handle;
	const HLOCAL made = allocate_block(side, LOCAL_MOVEABLE | GLOBAL_SHARED | (flags & ANY_DISCARDABLE), size);
	if (made) {
		RtlCopyMemory(made, (PVOID)block, size);
		release((ULONG_PTR)handle);
	}
	return made;
}

/* A new block takes the bytes the old one had, up to the new size. A movable handle keeps its value and leads to the new block; a fixed block is
 * replaced. A block is not discarded while it is locked, which no error tells. */
static HLOCAL resize_block(heap_side side, HLOCAL handle, SIZE_T size, UINT flags)
{
	if (!handle) {
		if (!(flags & LOCAL_MODIFY))
			LAST_ERROR = ERROR_NOT_ENOUGH_MEMORY;
		return NULL;
	}
	ULONG_PTR block = data_of((ULONG_PTR)handle);
	SIZE_T old = size_of(block);
	if (old == (SIZE_T)-1) {
		LAST_ERROR = ERROR_INVALID_HANDLE;
		return NULL;
	}
	if (flags & LOCAL_MODIFY)
		return modify_block(side, handle, block, old, flags);
	if (!size && any_movable()) {
		lock_tables();
		const address_slot *item = address_map_find(&block_marks, (ULONG_PTR)handle);
		const BOOLEAN locked = item && item->value & MOST_LOCKS;
		unlock_tables();
		if (locked)
			return NULL;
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

HLOCAL WINAPI RavenLocalReAlloc(HLOCAL handle, SIZE_T size, UINT flags) { return resize_block(on_local, handle, size, flags); }
HLOCAL WINAPI RavenGlobalReAlloc(HLOCAL handle, SIZE_T size, UINT flags) { return resize_block(on_global, handle, size, flags); }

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
