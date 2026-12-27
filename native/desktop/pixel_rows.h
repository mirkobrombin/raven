#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <immintrin.h>

namespace raven {

// How the rows of an area are copied best. The rows of a surface lie a whole line apart, so every one starts in memory the processor
// does not expect: on Intel's processors the place of the next row is asked for while this one is copied. Doing so line by line takes up
// to an eighth less time than the library's copy on the newest; two older ones gain more, up to a fifth, from asking for the whole next
// row first and leaving the copy to the library. AMD's copy a blit's rows fastest with the library alone.
enum class RowCopy { plain, lines, whole };

inline RowCopy row_copy()
{
	static const RowCopy way = [] {
		__builtin_cpu_init();
		if (__builtin_cpu_is("icelake-server") || __builtin_cpu_is("sapphirerapids"))
			return RowCopy::whole;
		return __builtin_cpu_is("intel") && __builtin_cpu_supports("avx2") ? RowCopy::lines : RowCopy::plain;
	}();
	return way;
}

__attribute__((target("avx2"))) inline void copy_line(uint8_t *to, const uint8_t *from)
{
	const auto low = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(from));
	const auto high = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(from + 32));
	_mm256_storeu_si256(reinterpret_cast<__m256i *>(to), low);
	_mm256_storeu_si256(reinterpret_cast<__m256i *>(to + 32), high);
}

// Copies one row of at least 64 bytes that does not overlap its place; the last lines of an uneven row are copied over each other.
__attribute__((target("avx2"))) inline void copy_row_lines(uint8_t *to, const uint8_t *from, size_t bytes, ptrdiff_t next)
{
	size_t at = 0;
	for (; at + 64 <= bytes; at += 64) {
		__builtin_prefetch(to + next + at, 1, 3);
		copy_line(to + at, from + at);
	}
	if (at < bytes)
		copy_line(to + bytes - 64, from + bytes - 64);
}

// Copies the rows of an area from one surface to another, or one row many times when the source does not step.
inline void copy_rows(uint8_t *to, ptrdiff_t to_step, const uint8_t *from, ptrdiff_t from_step, size_t bytes, int64_t rows)
{
	// A row longer than this is one the processor follows by itself.
	constexpr size_t line = 64, longest = 4096;
	const auto way = row_copy();
	const size_t ahead = way == RowCopy::whole && bytes >= line * 2 ? (bytes < longest ? bytes : longest) : 0;
	const bool lines = way == RowCopy::lines && bytes >= line && bytes <= longest;
	for (int64_t row = 0; row < rows; ++row) {
		uint8_t *const place = to + row * to_step;
		const uint8_t *const source = from + row * from_step;
		if (lines && (place + bytes <= source || source + bytes <= place)) {
			copy_row_lines(place, source, bytes, row + 1 < rows ? to_step : 0);
			continue;
		}
		if (row + 1 < rows)
			for (size_t at = 0; at < ahead; at += line)
				__builtin_prefetch(place + to_step + at, 1, 3);
		std::memmove(place, source, bytes);
	}
}

}
