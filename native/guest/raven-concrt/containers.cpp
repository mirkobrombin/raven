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

class Vector {
public:
	Vector(void *vector, size_t element_size) : vector_(vector), own_(*static_cast<VectorStorage *>(vector)), element_size_(element_size) {}

	// The first block is as large as the first request for room.
	void begin_with(size_t segments)
	{
		if (!own_.first_block)
			InterlockedCompareExchangePointer(reinterpret_cast<void *volatile *>(&own_.first_block), reinterpret_cast<void *>(segments), nullptr);
	}

	// Makes the segment's memory when `index` is its first element, and waits for the thread that makes it otherwise.
	char *segment(size_t number, bool make)
	{
		if (number >= few_segments)
			use_table();
		void *volatile *place = own_.segments + number;
		if (make && !*place) {
			const size_t together = own_.first_block;
			if (number < together) {
				if (!number)
					make_together(together);
			} else {
				store(place, allocate(size_of(number)));
			}
		}
		Concurrency::details::_SpinWaitBackoffNone spin(Concurrency::details::_UnderlyingYield);
		while (!*place)
			spin._SpinOnce();
		if (reinterpret_cast<ULONG_PTR>(*place) <= no_memory)
			throw std::bad_alloc();
		return static_cast<char *>(*place);
	}

	char *element(size_t index)
	{
		const size_t number = segment_of(index);
		return segment(number, false) + (index - base_of(number)) * element_size_;
	}

	// Calls a function for each run of elements that lie together.
	template <class Function>
	void each_run(size_t begin, size_t end, bool make, Function function)
	{
		while (begin < end) {
			const size_t number = segment_of(begin);
			const size_t start = base_of(number);
			const size_t stop = (std::min)(end, start + size_of(number));
			char *memory = segment(number, make && begin == start);
			function(memory + (begin - start) * element_size_, stop - begin, begin);
			begin = stop;
		}
	}

	void grow(size_t begin, size_t end, void(__cdecl *init)(void *, const void *, size_t), const void *source)
	{
		begin_with(segment_of(end - 1) + 1);
		// The segment of the first block that others wait for must be made even when this range begins inside a later one of them.
		each_run(begin, end, true, [&](char *memory, size_t count, size_t) { init(memory, source, count); });
	}
