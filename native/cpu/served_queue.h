#pragma once

#include <cstddef>

namespace raven {

// One producer per guest thread; indices count records and publish their contents with release ordering. The consumer is the thread's
// own host thread beside the turn or the thread in the turn that flushes every ring; `draining` is set while one of them is at it.
struct ServedQueue {
	static constexpr size_t head = 16, tail = 17, enabled = 18, gl_elements = 19, draining = 22;
	static constexpr size_t records = 32, words = 16, capacity = 16;
};

// The ring of the drawing a guest thread leaves its own host thread, past the first page of its block, as Windows batches such calls: the
// guest goes on at once, and the host thread draws while it waits for the thread's next call, before which everything is drawn. The
// guest leaves drawing only while `enabled` is 1; `limit` is the head at which it looks at the tail again. A record is its kind, the
// context, and the call's other arguments in order (see the drawn preludes); a text brings its characters.
struct DrawingQueue {
	enum Kind : uint64_t { move = 1, line, copy, paint, text, fill };
	static constexpr size_t head = 512, enabled = 513, limit = 514, tail = 520;
	static constexpr size_t records = 544, words = 32, capacity = 32, characters = 5, most_characters = (words - characters) * 4;
	// Whether a block has the ring, among the words of its first page, and the size of one that has.
	static constexpr size_t present = 23, block_size = 16384;
	static_assert((records + words * capacity) * 8 <= block_size);
};

}
