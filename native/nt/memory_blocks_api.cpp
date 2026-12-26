// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The blocks of the global and the local heap for programs whose heap the runtime keeps; the guest RTL has the same rules for the others.

#include "kernel_context.h"

namespace raven {

namespace {

constexpr uint32_t movable_flag = 2, zero_flag = 0x40, modify_flag = 0x80, shared_flag = 0x2000, local_flags = 0x0f72, any_discardable = 0x0f00;
constexpr uint32_t most_locks = 0xff, discarded_flag = 0x4000, invalid_flag = 0x8000;
constexpr uint32_t error_invalid_handle = 6, error_not_enough_memory = 8, error_invalid_parameter = 87, error_discarded = 157, error_not_locked = 158;

uint32_t marks_from(bool global, uint32_t flags, uint32_t kept)
{
	const uint32_t discardable = global ? 0x100 : any_discardable;
	return kept | (flags & discardable ? discardable : 0);
}

uint64_t allocate_block(GuestAllocator &allocator, bool global, uint32_t flags, uint64_t size)
{
	if (flags & movable_flag) {
		const auto handle = allocator.allocate_movable(size, flags & zero_flag);
		if (auto *const marks = handle ? allocator.marks(handle) : nullptr)
			*marks = marks_from(global, flags, global ? flags & shared_flag : 0);
		return handle;
	}
	// A fixed block of the global heap has at least one byte.
	const uint64_t asked = global && !size ? 1 : size;
	const auto address = allocator.allocate(asked, flags & zero_flag);
	if (address && !asked)
		allocator.mark_empty(address);
	return address;
}

// A movable block without bytes is what Windows calls discarded: it has a handle, and nothing to lock. A count that is full stays so.
void lock_block(ApiCall &call, GuestAllocator &allocator)
{
	if (!call[0]) {
		call.ret(0);
		return;
	}
	const auto block = allocator.data(call[0]);
	const auto size = allocator.size(block);
	if (size == UINT64_MAX) {
		call.fail(error_invalid_handle);
		return;
	}
	if (auto *const marks = allocator.marks(call[0])) {
		if (!size) {
			call.fail(error_discarded);
			return;
		}
		if ((*marks & most_locks) < most_locks)
			++*marks;
	}
	call.ret(block);
}

// True while the block is still locked. A fixed one always is on the global heap, and never on the local one.
void unlock_block(ApiCall &call, GuestAllocator &allocator, bool global)
{
	auto *const marks = allocator.marks(call[0]);
	if (!marks && global && call[0]) {
		call.ret(1);
		return;
	}
	if (!marks || !(*marks & most_locks)) {
		call.fail(error_not_locked);
		return;
	}
	const uint32_t left = --*marks & most_locks;
	if (!left)
		call.set_last_error(0);
	call.ret(left != 0);
}

// Whether a movable block may be discarded is all that changes. It never becomes fixed again; a fixed one of the global heap becomes movable
// with a handle of its own, and one of the local heap stays what it is.
void modify_block(ApiCall &call, GuestAllocator &allocator, bool global, uint64_t size)
{
	const uint32_t flags = call.u32(2);
	if (auto *const marks = allocator.marks(call[0])) {
		*marks = marks_from(global, flags, *marks & (most_locks | shared_flag));
		call.ret(call[0]);
		return;
	}
	if (!global || !(flags & movable_flag)) {
		call.ret(call[0]);
		return;
	}
	const auto handle = allocate_block(allocator, global, movable_flag | shared_flag | (flags & any_discardable), size);
	if (!handle) {
		call.fail(error_not_enough_memory);
		return;
	}
	if (size)
		call.write(handle, call.read(call[0], size));
	allocator.release(call[0]);
	call.ret(handle);
}

void resize_block(ApiCall &call, GuestAllocator &allocator, bool global)
{
	const uint32_t flags = call.u32(2);
	if (!call[0]) {
		if (!(flags & modify_flag))
			call.set_last_error(error_not_enough_memory);
		call.ret(0);
		return;
	}
	const auto block = allocator.data(call[0]);
	const auto old = allocator.size(block);
	if (old == UINT64_MAX) {
		call.fail(error_invalid_handle);
		return;
	}
	if (flags & modify_flag) {
		modify_block(call, allocator, global, old);
		return;
	}
	// A block is not discarded while it is locked, which no error tells.
	if (const auto *const marks = allocator.marks(call[0]); marks && !call[1] && *marks & most_locks) {
		call.ret(0);
		return;
	}
	const auto address = allocator.allocate(call[1], flags & zero_flag);
	if (!address) {
		call.fail(error_not_enough_memory);
		return;
	}
	if (const auto kept = std::min<uint64_t>(old, call[1]))
		call.write(address, call.read(block, kept));
	if (!call[1])
		allocator.mark_empty(address);
	if (allocator.movable(call[0])) {
		allocator.move(call[0], address);
		call.ret(call[0]);
		return;
	}
	allocator.release(call[0]);
	call.ret(address);
}

}

void register_block_api(ApiRegistry &registry, GuestAllocator &allocator)
{
	for (const bool global : {false, true}) {
		const std::string heap = global ? "Global" : "Local";
		registry.add(heap + "Alloc", 2, [&allocator, global](ApiCall &call) {
			if (!global && call.u32(0) & ~local_flags) {
				call.fail(error_invalid_parameter);
				return;
			}
			if (const auto block = allocate_block(allocator, global, call.u32(0), call[1]))
				call.ret(block);
			else
				call.fail(error_not_enough_memory);
		});
		registry.add(heap + "Free", 1, [&allocator](ApiCall &call) {
			if (call[0] && !allocator.release(call[0]))
				call.fail(error_invalid_handle, call[0]);
			else
				call.ret(0);
		});
		registry.add(heap + "Lock", 1, [&allocator](ApiCall &call) { lock_block(call, allocator); });
		registry.add(heap + "Unlock", 1, [&allocator, global](ApiCall &call) { unlock_block(call, allocator, global); });
		registry.add(heap + "ReAlloc", 3, [&allocator, global](ApiCall &call) { resize_block(call, allocator, global); });
		registry.add(heap + "Size", 1, [&allocator](ApiCall &call) {
			const auto size = allocator.size(allocator.data(call[0]));
			if (size == UINT64_MAX)
				call.fail(error_invalid_handle);
			else
				call.ret(size);
		});
		registry.add(heap + "Handle", 1, [&allocator](ApiCall &call) {
			if (allocator.size(call[0]) == UINT64_MAX)
				call.fail(error_invalid_handle);
			else
				call.ret(allocator.handle(call[0]));
		});
		registry.add(heap + "Flags", 1, [&allocator](ApiCall &call) {
			const auto size = allocator.size(allocator.data(call[0]));
			const auto *const marks = allocator.marks(call[0]);
			if (size == UINT64_MAX)
				call.fail(error_invalid_handle, invalid_flag);
			else
				call.ret(!marks ? 0 : *marks | (size ? 0 : discarded_flag));
		});
	}
}

}
