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
