#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace raven {

// Copies the rows of an area from one surface to another, or one row many times when the source does not step. The rows of a surface lie
// a whole line apart, so every one starts in memory the processor does not expect: Intel's take a fifth less time when the next row is
// asked for while this one is copied, and AMD's gain nothing from it.
inline void copy_rows(uint8_t *to, ptrdiff_t to_step, const uint8_t *from, ptrdiff_t from_step, size_t bytes, int64_t rows)
{
	static const bool asks = [] {
		__builtin_cpu_init();
		return __builtin_cpu_is("intel") != 0;
	}();
	// A row longer than this is one the processor follows by itself.
	constexpr size_t line = 64, longest = 4096;
	const size_t ahead = asks && bytes >= line * 2 ? (bytes < longest ? bytes : longest) : 0;
	for (int64_t row = 0; row < rows; ++row) {
		uint8_t *const place = to + row * to_step;
		if (row + 1 < rows)
			for (size_t at = 0; at < ahead; at += line)
				__builtin_prefetch(place + to_step + at, 1, 3);
		std::memmove(place, from + row * from_step, bytes);
	}
}

}
