// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What concurrent_queue, concurrent_vector, the concurrent hash containers and combinable leave to the library.

#include "engine.h"

#include <concurrent_queue.h>
#include <concurrent_unordered_map.h>
#include <concurrent_vector.h>

#include <algorithm>
#include <stdexcept>
#include <string.h>

using raven::Guard;

namespace {

// How every page begins; the items follow.
struct Page {
	Page *next;
	size_t mask;
};

// The front and the back have a lock each; `count` tells the front what the back has finished.
struct QueueState {
	SRWLOCK back;
	SRWLOCK front;
	Page *first;
	Page *last;
	size_t put;
	size_t taken;
	volatile LONG_PTR count;
};

struct QueueIterator {
	const Concurrency::details::_Concurrent_queue_base_v4 *queue;
	Page *page;
	size_t index;
	size_t left;
	size_t item_size;
	size_t page_items;
};

struct VectorStorage {
	void *(__cdecl *allocator)(void *vector, size_t count);
	void *few[3];
	volatile size_t first_block;
	volatile size_t size;
	void **volatile segments;
};

constexpr size_t few_segments = 3;
constexpr size_t all_segments = sizeof(size_t) * 8;
// A segment whose memory could not be had holds a small number instead of an address.
constexpr ULONG_PTR no_memory = 63;

size_t base_of(size_t segment)
{
	return static_cast<size_t>(1) << segment & ~static_cast<size_t>(1);
}

size_t size_of(size_t segment)
{
	return segment ? static_cast<size_t>(1) << segment : 2;
}

size_t segment_of(size_t index)
{
	return raven::highest_bit(index | 1);
}

[[noreturn]] void refuse(size_t reason)
{
	switch (reason) {
	case 0:
		throw std::out_of_range("Index out of range");
	case 1:
		throw std::range_error("Index out of segments table range");
	default:
		throw std::range_error("Index is inside segment which failed to be allocated");
	}
}
