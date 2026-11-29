#pragma once

#include <cstddef>

namespace raven {

// One producer per guest thread; indices count records and publish their contents with release ordering. The consumer is the thread's
// own host thread beside the turn or the thread in the turn that flushes every ring; `draining` is set while one of them is at it.
struct ServedQueue {
	static constexpr size_t head = 16, tail = 17, enabled = 18, gl_elements = 19, draining = 20;
	static constexpr size_t records = 32, words = 16, capacity = 16;
};

}
