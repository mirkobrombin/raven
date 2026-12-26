#include "api.h"
#include "gdi.h"

#include <algorithm>
#include <cstring>

// CopyImage. A copy of a bitmap is one for the display, a monochrome one, or a section of its own depth; to another size, each of its
// pixels is the one of the original under its centre, but a monochrome one joins those it stands for and one of 32 bits that is larger
// lies between those of the original.

namespace raven {

namespace {

constexpr uint32_t image_bitmap = 0, image_cursor = 2;
constexpr uint32_t one_bit = 1, return_original = 4, delete_original = 8, default_size = 0x40, section_copy = 0x2000, share = 0x8000;
constexpr uint32_t error_invalid_handle = 6, error_not_enough_memory = 8, error_invalid_parameter = 87, error_invalid_icon = 1402;
constexpr uint32_t default_icon_size = 32;
constexpr uint32_t black = 0, white = 0xffffff;

// The first byte of a row of the image, counted from its top.
size_t row_at(const DesktopBitmap &bitmap, size_t row)
{
	return (bitmap.top_down ? row : bitmap.height - 1 - row) * bitmap_row_bytes(bitmap);
}

bool black_and_white(const DesktopBitmap &bitmap)
{
	return bitmap.depth == 1 && (bitmap.palette.empty() || (bitmap.palette[0] == black && bitmap.palette[1] == white) ||
		(bitmap.palette[0] == white && bitmap.palette[1] == black));
}

uint32_t pixel_value(uint32_t depth, const uint8_t *line, size_t column)
{
	if (depth < 8) {
		const size_t each = 8 / depth;
		return line[column / each] >> ((each - 1 - column % each) * depth) & ((1U << depth) - 1);
	}
	uint32_t value = 0;
	std::memcpy(&value, line + column * (depth / 8), depth / 8);
	return value;
}

void write_value(uint32_t depth, uint32_t value, uint8_t *to, size_t target)
{
	if (depth >= 8) {
		std::memcpy(to + target * (depth / 8), &value, depth / 8);
		return;
	}
	const size_t each = 8 / depth, shift = (each - 1 - target % each) * depth;
	const uint32_t mask = (1U << depth) - 1;
	to[target / each] = uint8_t((to[target / each] & ~(mask << shift)) | (value & mask) << shift);
}

bool light(uint32_t color) { return color_red(color) + color_green(color) + color_blue(color) > 382; }

bool same_values(const DesktopBitmap &from, const DesktopBitmap &to)
{
	return from.depth == to.depth && (from.depth != 1 || from.palette == to.palette);
}

void copy_pixels(const DesktopBitmap &from, DesktopBitmap &to)
{
	const auto source = from.pixels();
	const auto target = to.pixels();
	const bool same = same_values(from, to);
	const auto under = [](size_t place, size_t size, size_t source_size) { return (2 * place + 1) * source_size / (2 * size); };
	for (size_t y = 0; y < to.height; ++y) {
		const uint8_t *const line = source.data() + row_at(from, under(y, to.height, from.height));
		uint8_t *const out = target.data() + row_at(to, y);
		for (size_t x = 0; x < to.width; ++x) {
			const size_t column = under(x, to.width, from.width);
			if (same) {
				write_value(to.depth, pixel_value(from.depth, line, column), out, x);
				continue;
			}
			const uint32_t color = bitmap_color(from, line, int64_t(column));
			if (to.depth == 1)
				write_value(1, light(color), out, x);
			else
				write_value(32, uint32_t(color_red(color)) << 16 | uint32_t(color_green(color)) << 8 | color_blue(color), out, x);
		}
	}
}
