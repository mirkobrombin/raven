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

private:
	void use_table()
	{
		void **few = own_.few;
		if (own_.segments != few)
			return;
		auto *table = static_cast<void **>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, all_segments * sizeof(void *)));
		if (!table)
			throw std::bad_alloc();
		Concurrency::details::_SpinWaitBackoffNone spin(Concurrency::details::_UnderlyingYield);
		for (size_t each = 0; each < few_segments; ++each) {
			while (!static_cast<void *volatile *>(few)[each])
				spin._SpinOnce();
			table[each] = few[each];
		}
		if (InterlockedCompareExchangePointer(reinterpret_cast<void *volatile *>(&own_.segments), table, few) != few)
			HeapFree(GetProcessHeap(), 0, table);
	}

	void *allocate(size_t count)
	{
		try {
			return own_.allocator(vector_, count);
		} catch (...) {
			return reinterpret_cast<void *>(no_memory);
		}
	}

	void make_together(size_t segments)
	{
		char *memory = static_cast<char *>(allocate(size_of(segments - 1) + base_of(segments - 1)));
		const bool made = reinterpret_cast<ULONG_PTR>(memory) > no_memory;
		// The later ones are written into the larger table first, for nobody looks at them before the first one is there.
		if (segments > few_segments) {
			auto *table = static_cast<void **>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, all_segments * sizeof(void *)));
			if (table) {
				for (size_t each = 0; each < segments; ++each)
					table[each] = made ? memory + base_of(each) * element_size_ : memory;
				void **few = own_.few;
				if (InterlockedCompareExchangePointer(reinterpret_cast<void *volatile *>(&own_.segments), table, few) != few)
					HeapFree(GetProcessHeap(), 0, table);
			}
		}
		for (size_t each = 0; each < segments && (each < few_segments || own_.segments != own_.few); ++each)
			store(own_.segments + each, made ? memory + base_of(each) * element_size_ : memory);
		for (size_t each = 0; each < few_segments && each < segments; ++each)
			store(own_.few + each, made ? memory + base_of(each) * element_size_ : memory);
	}

	static void store(void *volatile *place, void *value) { InterlockedExchangePointer(place, value); }

	void *vector_;
	VectorStorage &own_;
	size_t element_size_;
};

size_t segments_made(const VectorStorage &own)
{
	const size_t most = own.segments == own.few ? few_segments : all_segments;
	size_t count = 0;
	while (count < most && reinterpret_cast<ULONG_PTR>(own.segments[count]) > no_memory)
		++count;
	return count;
}

}

unsigned long raven::highest_bit(size_t value)
{
	unsigned long result = 0;
#ifdef _WIN64
	_BitScanReverse64(&result, value);
#else
	_BitScanReverse(&result, value);
#endif
	return result;
}

namespace Concurrency {

namespace details {

_CONCRTIMP unsigned long Log2(size_t value)
{
	return raven::highest_bit(value);
}

_Concurrent_queue_base_v4::_Concurrent_queue_base_v4(size_t item_size)
{
	_Items_per_page = item_size <= 8 ? 32 : item_size <= 16 ? 16 : item_size <= 32 ? 8 : item_size <= 64 ? 4 : item_size <= 128 ? 2 : 1;
	_Item_size = item_size;
	_My_rep = reinterpret_cast<_Concurrent_queue_rep *>(new QueueState{});
}

_Concurrent_queue_base_v4::~_Concurrent_queue_base_v4()
{
	delete reinterpret_cast<QueueState *>(_My_rep);
}

namespace {

// Finds the place for one more item, lets `make` fill it and shows it to the front.
template <class Allocate, class Release, class Make>
void put(QueueState &state, size_t page_items, Allocate allocate, Release release, Make make)
{
	Guard hold(state.back);
	const size_t index = state.put % page_items;
	if (!index) {
		auto *page = reinterpret_cast<Page *>(allocate());
		if (!page)
			throw std::bad_alloc();
		page->next = nullptr;
		page->mask = 0;
		try {
			make(page, index);
		} catch (...) {
			release(page);
			throw;
		}
		(state.last ? state.last->next : state.first) = page;
		state.last = page;
	} else {
		make(state.last, index);
	}
	++state.put;
	InterlockedIncrementSizeT(reinterpret_cast<volatile SIZE_T *>(&state.count));
}

}

void _Concurrent_queue_base_v4::_Internal_push(const void *source)
{
	put(*reinterpret_cast<QueueState *>(_My_rep), _Items_per_page, [this] { return _Allocate_page(); },
		[this](Page *page) { _Deallocate_page(reinterpret_cast<_Page *>(page)); },
		[&](Page *page, size_t index) { _Copy_item(*reinterpret_cast<_Page *>(page), index, source); });
}

void _Concurrent_queue_base_v4::_Internal_move_push(void *source)
{
	put(*reinterpret_cast<QueueState *>(_My_rep), _Items_per_page, [this] { return _Allocate_page(); },
		[this](Page *page) { _Deallocate_page(reinterpret_cast<_Page *>(page)); },
		[&](Page *page, size_t index) { _Move_item(*reinterpret_cast<_Page *>(page), index, source); });
}

bool _Concurrent_queue_base_v4::_Internal_pop_if_present(void *destination)
{
	QueueState &state = *reinterpret_cast<QueueState *>(_My_rep);
	if (state.count <= 0)
		return false;
	Guard hold(state.front);
	if (state.count <= 0)
		return false;
	const size_t index = state.taken % _Items_per_page;
	if (!index && state.taken) {
		Page *empty = state.first;
		state.first = empty->next;
		_Deallocate_page(reinterpret_cast<_Page *>(empty));
	}
	// The item is gone even when the program's assignment throws.
	struct Taken {
		QueueState &state;
		~Taken()
		{
			++state.taken;
			InterlockedDecrementSizeT(reinterpret_cast<volatile SIZE_T *>(&state.count));
		}
	} taken{state};
	_Assign_and_destroy_item(destination, *reinterpret_cast<_Page *>(state.first), index);
	return true;
}

size_t _Concurrent_queue_base_v4::_Internal_size() const
{
	return static_cast<size_t>(reinterpret_cast<const QueueState *>(_My_rep)->count);
}

bool _Concurrent_queue_base_v4::_Internal_empty() const
{
	return reinterpret_cast<const QueueState *>(_My_rep)->count <= 0;
}

void _Concurrent_queue_base_v4::_Internal_finish_clear()
{
	QueueState &state = *reinterpret_cast<QueueState *>(_My_rep);
	while (Page *page = state.first) {
		state.first = page->next;
		_Deallocate_page(reinterpret_cast<_Page *>(page));
	}
	state = QueueState{};
}

void _Concurrent_queue_base_v4::_Internal_swap(_Concurrent_queue_base_v4 &other)
{
	_Concurrent_queue_rep *state = _My_rep;
	_My_rep = other._My_rep;
	other._My_rep = state;
	const size_t items = _Items_per_page;
	const_cast<size_t &>(_Items_per_page) = other._Items_per_page;
	const_cast<size_t &>(other._Items_per_page) = items;
	const size_t size = _Item_size;
	const_cast<size_t &>(_Item_size) = other._Item_size;
	const_cast<size_t &>(other._Item_size) = size;
}

void _Concurrent_queue_base_v4::_Internal_throw_exception() const
{
	throw std::bad_alloc();
}

namespace {

void *item_of(const QueueIterator &iterator)
{
	return iterator.left ? reinterpret_cast<char *>(iterator.page + 1) + iterator.index * iterator.item_size : nullptr;
}

}

_Concurrent_queue_iterator_base_v4::_Concurrent_queue_iterator_base_v4(const _Concurrent_queue_base_v4 &queue)
{
	// The members are the queue's own, in the order the header gives them.
	struct Layout {
		void *functions;
		QueueState *state;
		size_t page_items;
		size_t item_size;
	};
	const Layout &layout = reinterpret_cast<const Layout &>(queue);
	const QueueState &state = *layout.state;
	auto *own = new QueueIterator{&queue, state.first, state.taken % layout.page_items, static_cast<size_t>(state.count), layout.item_size,
		layout.page_items};
	if (own->left && !own->index && state.taken)
		own->page = own->page->next;
	_My_rep = reinterpret_cast<_Concurrent_queue_iterator_rep *>(own);
	_My_item = item_of(*own);
}

_Concurrent_queue_iterator_base_v4::~_Concurrent_queue_iterator_base_v4()
{
	delete reinterpret_cast<QueueIterator *>(_My_rep);
	_My_rep = nullptr;
}

void _Concurrent_queue_iterator_base_v4::_Assign(const _Concurrent_queue_iterator_base_v4 &other)
{
	if (this == &other)
		return;
	auto *copy = other._My_rep ? new QueueIterator(*reinterpret_cast<const QueueIterator *>(other._My_rep)) : nullptr;
	delete reinterpret_cast<QueueIterator *>(_My_rep);
	_My_rep = reinterpret_cast<_Concurrent_queue_iterator_rep *>(copy);
	_My_item = other._My_item;
}

void _Concurrent_queue_iterator_base_v4::_Advance()
{
	QueueIterator &own = *reinterpret_cast<QueueIterator *>(_My_rep);
	if (own.left && --own.left && ++own.index == own.page_items) {
		own.page = own.page->next;
		own.index = 0;
	}
	_My_item = item_of(own);
}

_Concurrent_vector_base_v4::~_Concurrent_vector_base_v4()
{
	VectorStorage &own = *reinterpret_cast<VectorStorage *>(this);
	if (own.segments != own.few)
		HeapFree(GetProcessHeap(), 0, own.segments);
}

size_t _Concurrent_vector_base_v4::_Segment_index_of(size_t index)
{
	return segment_of(index);
}

size_t _Concurrent_vector_base_v4::_Internal_capacity() const
{
	return base_of(segments_made(*reinterpret_cast<const VectorStorage *>(this)));
}

void _Concurrent_vector_base_v4::_Internal_throw_exception(size_t reason) const
{
	refuse(reason);
}

void _Concurrent_vector_base_v4::_Internal_reserve(size_t count, size_t element_size, size_t most)
{
	if (count > most)
		throw std::length_error("argument to concurrent_vector::reserve() exceeds concurrent_vector::max_size()");
	if (!count)
		return;
	Vector vector(this, element_size);
	vector.begin_with(segment_of(count - 1) + 1);
	const VectorStorage &own = *reinterpret_cast<const VectorStorage *>(this);
	for (size_t number = segments_made(own); base_of(number) < count; number = segments_made(own))
		vector.segment(number, true);
}

size_t _Concurrent_vector_base_v4::_Internal_grow_by(size_t delta, size_t element_size, _My_internal_array_op2 init, const void *source)
{
	VectorStorage &own = *reinterpret_cast<VectorStorage *>(this);
	const size_t before = InterlockedExchangeAddSizeT(&own.size, delta);
	if (delta)
		Vector(this, element_size).grow(before, before + delta, init, source);
	return before;
}

size_t _Concurrent_vector_base_v4::_Internal_grow_to_at_least_with_result(size_t size, size_t element_size, _My_internal_array_op2 init,
	const void *source)
{
	VectorStorage &own = *reinterpret_cast<VectorStorage *>(this);
	size_t before = own.size;
	while (before < size) {
		const size_t seen = reinterpret_cast<size_t>(InterlockedCompareExchangePointer(reinterpret_cast<void *volatile *>(&own.size),
			reinterpret_cast<void *>(size), reinterpret_cast<void *>(before)));
		if (seen == before) {
			Vector(this, element_size).grow(before, size, init, source);
			break;
		}
		before = seen;
	}
	// The elements another thread adds are there only when their memory is.
	if (size)
		for (size_t number = 0; number <= segment_of(size - 1); ++number)
			Vector(this, element_size).segment(number, false);
	return before;
}

void *_Concurrent_vector_base_v4::_Internal_push_back(size_t element_size, size_t &index)
{
	VectorStorage &own = *reinterpret_cast<VectorStorage *>(this);
	index = InterlockedExchangeAddSizeT(&own.size, 1);
	Vector vector(this, element_size);
	vector.begin_with(segment_of(index) + 1);
	const size_t number = segment_of(index);
	return vector.segment(number, base_of(number) == index) + (index - base_of(number)) * element_size;
}

size_t _Concurrent_vector_base_v4::_Internal_clear(_My_internal_array_op1 destroy)
{
	VectorStorage &own = *reinterpret_cast<VectorStorage *>(this);
	const size_t size = own.size;
	own.size = 0;
	// The functions of the program know the size of an element, so each segment is given back from its own beginning.
	const size_t made = segments_made(own);
	for (size_t number = made; number--;)
		if (base_of(number) < size)
			destroy(own.segments[number], (std::min)(size - base_of(number), size_of(number)));
	return made;
}

void *_Concurrent_vector_base_v4::_Internal_compact(size_t element_size, void *table, _My_internal_array_op1 destroy, _My_internal_array_op2 copy)
{
	struct OldSegments {
		size_t first_block;
		void *segments[all_segments];
	};
	VectorStorage &own = *reinterpret_cast<VectorStorage *>(this);
	OldSegments &old = *static_cast<OldSegments *>(table);
	const size_t size = own.size;
	const size_t made = segments_made(own);
	const size_t needed = size ? segment_of(size - 1) + 1 : 0;
	const size_t together = own.first_block;
	if (made <= needed && together >= needed)
		return nullptr;
	old.first_block = 0;
	memset(old.segments, 0, sizeof(old.segments));
	size_t kept = (std::min)(together, made);
	if (together != needed && needed) {
		// Everything goes into one block of just the segments that are needed.
		char *memory = static_cast<char *>(own.allocator(this, base_of(needed)));
		size_t done = 0;
		try {
			for (size_t number = 0; number < needed; ++number) {
				const size_t count = (std::min)(size - base_of(number), size_of(number));
				copy(memory + base_of(number) * element_size, own.segments[number], count);
				done += count;
			}
		} catch (...) {
			for (size_t number = 0; number < needed && base_of(number) < done; ++number)
				destroy(memory + base_of(number) * element_size, (std::min)(done - base_of(number), size_of(number)));
			throw;
		}
		for (size_t number = 0; number < needed; ++number) {
			destroy(own.segments[number], (std::min)(size - base_of(number), size_of(number)));
			old.segments[number] = own.segments[number];
			own.segments[number] = memory + base_of(number) * element_size;
		}
		old.first_block = kept;
		own.first_block = needed;
		kept = needed;
	} else if (!needed) {
		old.first_block = kept;
		own.first_block = 0;
		kept = 0;
	}
	for (size_t number = (std::max)(kept, needed); number < made; ++number) {
		old.segments[number] = own.segments[number];
		own.segments[number] = nullptr;
	}
	if (!needed)
		for (size_t number = 0; number < made; ++number) {
			old.segments[number] = own.segments[number] ? own.segments[number] : old.segments[number];
			own.segments[number] = nullptr;
		}
	return table;
}

void _Concurrent_vector_base_v4::_Internal_copy(const _Concurrent_vector_base_v4 &source, size_t element_size, _My_internal_array_op2 copy)
{
	VectorStorage &own = *reinterpret_cast<VectorStorage *>(this);
	const size_t size = reinterpret_cast<const VectorStorage &>(source).size;
	own.size = 0;
	if (!size)
		return;
	Vector to(this, element_size);
	Vector from(const_cast<_Concurrent_vector_base_v4 *>(&source), element_size);
	to.begin_with(segment_of(size - 1) + 1);
	to.each_run(0, size, true, [&](char *memory, size_t count, size_t begin) {
		copy(memory, from.element(begin), count);
		own.size = begin + count;
	});
}

void _Concurrent_vector_base_v4::_Internal_assign(const _Concurrent_vector_base_v4 &source, size_t element_size, _My_internal_array_op1 destroy,
	_My_internal_array_op2 assign, _My_internal_array_op2 copy)
{
	VectorStorage &own = *reinterpret_cast<VectorStorage *>(this);
	const size_t size = reinterpret_cast<const VectorStorage &>(source).size;
	Vector to(this, element_size);
	Vector from(const_cast<_Concurrent_vector_base_v4 *>(&source), element_size);
	const size_t before = own.size;
	if (before > size) {
		own.size = size;
		to.each_run(size, before, false, [&](char *memory, size_t count, size_t) { destroy(memory, count); });
	}
	const size_t common = (std::min)(before, size);
	to.each_run(0, common, false, [&](char *memory, size_t count, size_t begin) { assign(memory, from.element(begin), count); });
	if (size > common) {
		to.begin_with(segment_of(size - 1) + 1);
		const size_t made = segments_made(own);
		for (size_t number = made; number <= segment_of(size - 1); ++number)
			to.segment(number, true);
		to.each_run(common, size, false, [&](char *memory, size_t count, size_t begin) {
			copy(memory, from.element(begin), count);
			own.size = begin + count;
		});
	}
}

void _Concurrent_vector_base_v4::_Internal_resize(size_t size, size_t element_size, size_t most, _My_internal_array_op1 destroy,
	_My_internal_array_op2 init, const void *source)
{
	VectorStorage &own = *reinterpret_cast<VectorStorage *>(this);
	const size_t before = own.size;
	if (size > before) {
		_Internal_reserve(size, element_size, most);
		own.size = size;
		Vector(this, element_size).each_run(before, size, false, [&](char *memory, size_t count, size_t) { init(memory, source, count); });
	} else {
		own.size = size;
		Vector(this, element_size).each_run(size, before, false, [&](char *memory, size_t count, size_t) { destroy(memory, count); });
	}
}

void _Concurrent_vector_base_v4::_Internal_swap(_Concurrent_vector_base_v4 &other)
{
	VectorStorage &left = *reinterpret_cast<VectorStorage *>(this);
	VectorStorage &right = reinterpret_cast<VectorStorage &>(other);
	const VectorStorage first{left.allocator, {left.few[0], left.few[1], left.few[2]}, left.first_block, left.size, left.segments};
	const bool left_small = left.segments == left.few;
	const bool right_small = right.segments == right.few;
	memcpy(left.few, right.few, sizeof(left.few));
	left.first_block = right.first_block;
	left.size = right.size;
	left.segments = right_small ? left.few : right.segments;
	memcpy(right.few, first.few, sizeof(right.few));
	right.first_block = first.first_block;
	right.size = first.size;
	right.segments = left_small ? right.few : first.segments;
}

extern _CONCRTIMP const unsigned char _Byte_reverse_table[256] = {
#include "reversed_bytes.inc"
};

}

}
