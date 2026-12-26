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
