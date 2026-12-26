#pragma once

#include "heap.h"
#include "memory.h"

#include <array>
#include <map>
#include <set>
#include <vector>

namespace raven {

// Guest memory for blocks that host handlers hand to the program (LocalAlloc, GlobalAlloc, message buffers).
// With the RTL component, the guest runs LocalAlloc and the functions on its blocks itself, over the process heap, and this allocator asks it for
// its blocks and for what a handle stands for; the maps below then stay empty. Otherwise blocks up to 4 KB share 64 KB chunks of private pages,
// cut in sizes that are powers of two from 16 bytes, the freed ones of each size kept for the next request of that size; a larger block
// has pages of its own. A reservation per small block would spend 64 KB of address space on each, which a 32-bit program runs out of.
class GuestAllocator {
public:
	GuestAllocator(NativeMemory &memory, NativeHeap &heap) : memory(memory), heap(heap) {}
	// Returns zero on exhaustion; zeroed blocks match HEAP_ZERO_MEMORY.
	uint64_t allocate(uint64_t size, bool zero = true);
	bool release(uint64_t address);
	// Usable size of a block, or UINT64_MAX when the address is not a block of this allocator.
	uint64_t size(uint64_t address);
	bool owns(uint64_t address);
	// A movable block (LMEM_MOVEABLE, GMEM_MOVEABLE) keeps its handle for life. The handle is the address the block started at, so what
	// reads a handle as a pointer keeps working until the block first moves; the first block then stays behind as the handle's anchor.
	uint64_t allocate_movable(uint64_t size, bool zero);
	bool movable(uint64_t handle) const { return movable_blocks.contains(handle); }
	// The marks of a movable block: how often it is locked in the low byte, and the flags it is told to have. Null for any other.
	uint32_t *marks(uint64_t handle);
	// The block a handle stands for, and the handle of a block; anything else maps to itself.
	uint64_t data(uint64_t handle) const;
	uint64_t handle(uint64_t block) const;
	// The block of a movable handle is now `block`; the one it had is released.
	void move(uint64_t handle, uint64_t block);
	// A block asked for with no bytes reports size zero, whatever the allocator set aside for it.
	void mark_empty(uint64_t block) { empty.insert(block); }

private:
	static constexpr size_t size_classes = 9;
	NativeMemory &memory;
	NativeHeap &heap;
	std::map<uint64_t, uint64_t> pages;
	// The small blocks given out, by address, with the size asked for; the free blocks of each size; the chunk being cut for each size.
	std::map<uint64_t, uint64_t> shared;
	std::array<std::vector<uint64_t>, size_classes> free_blocks;
	std::array<std::pair<uint64_t, uint64_t>, size_classes> cutting{};
	std::map<uint64_t, uint64_t> movable_blocks, moved_blocks;
	std::map<uint64_t, uint32_t> block_marks;
	std::set<uint64_t> empty;
	bool release_block(uint64_t address);
};

}
