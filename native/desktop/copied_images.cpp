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

// What a monochrome copy makes of the pixels that fall into one: the bits they all have, so that black lines stay.
void join_pixels(const DesktopBitmap &from, DesktopBitmap &to)
{
	const auto source = from.pixels();
	const auto target = to.pixels();
	const bool same = same_values(from, to);
	const auto first = [](size_t place, size_t size, size_t source_size) { return place * source_size / size; };
	const auto behind = [&](size_t place, size_t size, size_t source_size) {
		return std::max(first(place, size, source_size) + 1, first(place + 1, size, source_size));
	};
	for (size_t y = 0; y < to.height; ++y) {
		uint8_t *const out = target.data() + row_at(to, y);
		for (size_t x = 0; x < to.width; ++x) {
			uint32_t value = UINT32_MAX;
			for (size_t row = first(y, to.height, from.height); row < behind(y, to.height, from.height); ++row) {
				const uint8_t *const line = source.data() + row_at(from, row);
				for (size_t column = first(x, to.width, from.width); column < behind(x, to.width, from.width); ++column)
					value &= same ? pixel_value(from.depth, line, column) : uint32_t(light(bitmap_color(from, line, int64_t(column))));
			}
			write_value(to.depth, value, out, x);
		}
	}
}

// Where a pixel of an enlarged image lies in the original, whose first and last pixels stay the first and last: the pixel before it and
// the part of 256 that the next one has.
struct Between {
	size_t before, after;
	uint32_t part;

	Between(size_t place, size_t size, size_t source_size)
	{
		const uint64_t step = size > 1 ? (uint64_t(source_size - 1) << 16) / (size - 1) : 0, at = place * step;
		before = size_t(at >> 16);
		after = std::min(before + 1, source_size - 1);
		part = uint32_t(at >> 8 & 0xff);
	}
};

void enlarge_pixels(const DesktopBitmap &from, DesktopBitmap &to)
{
	const auto source = from.pixels();
	const auto target = to.pixels();
	const auto mix = [](uint32_t first, uint32_t second, uint32_t part) { return (first * (256 - part) + second * part) >> 8; };
	for (size_t y = 0; y < to.height; ++y) {
		const Between row(y, to.height, from.height);
		const uint8_t *const above = source.data() + row_at(from, row.before), *const below = source.data() + row_at(from, row.after);
		uint8_t *const out = target.data() + row_at(to, y);
		for (size_t x = 0; x < to.width; ++x) {
			const Between column(x, to.width, from.width);
			for (size_t part = 0; part < 4; ++part) {
				const size_t left = column.before * 4 + part, right = column.after * 4 + part;
				out[x * 4 + part] = uint8_t(mix(mix(above[left], above[right], column.part), mix(below[left], below[right], column.part), row.part));
			}
		}
	}
}

}

uint64_t NativeDesktop::copy_bitmap(uint64_t handle, uint32_t width, uint32_t height, uint32_t flags)
{
	const auto *source = objects.bitmap(handle);
	if (!source)
		throw error_invalid_handle;
	width = width ? width : source->width;
	height = height ? height : source->height;
	uint64_t made;
	if (flags & section_copy) {
		const auto masks = source->masks;
		const uint32_t depth = source->depth;
		auto palette = depth == 1 && source->palette.empty() ? std::vector<uint32_t>{black, white} : source->palette;
		made = allocate_dib(width, height, depth, false, std::move(palette));
		if (made)
			objects.bitmap(made)->masks = masks;
	} else {
		made = allocate_bitmap(width, height, (flags & one_bit) || black_and_white(*source) ? 1 : 32, false, true);
	}
	if (!made)
		throw error_not_enough_memory;
	source = objects.bitmap(handle);
	auto &copy = *objects.bitmap(made);
	// The bits of a monochrome bitmap without colors of its own are its pixels, black where they are 0.
	const bool one_color = (flags & one_bit) || black_and_white(*source);
	if (source->depth == 32 && copy.depth == 32) {
		if (width >= source->width && height >= source->height)
			enlarge_pixels(*source, copy);
		else
			copy_pixels(*source, copy);
	} else if (one_color) {
		join_pixels(*source, copy);
	} else {
		copy_pixels(*source, copy);
	}
	if (flags & delete_original)
		delete_bitmap(handle);
	return made;
}

uint64_t NativeDesktop::copy_icon(uint64_t handle, uint32_t width, uint32_t height, uint32_t flags)
{
	const auto *source = objects.icon(handle);
	if (!source)
		throw error_invalid_icon;
	const auto size = [flags](uint32_t asked, uint32_t own) { return asked ? asked : flags & default_size ? default_icon_size : own; };
	width = size(width, source->image.color.width);
	height = size(height, source->image.color.height);
	if ((flags & return_original) && width == source->image.color.width && height == source->image.color.height)
		return handle;
	auto copy = *source;
	copy.shared = (flags & share) != 0;
	resize_icon(copy, width, height);
	const bool shared = source->shared;
	const uint64_t made = objects.add(std::move(copy));
	if (!made)
		throw error_not_enough_memory;
	if ((flags & delete_original) && !shared)
		objects.erase(handle);
	return made;
}

void NativeDesktop::register_image_copies(ApiRegistry &registry)
{
	registry.add("CopyImage", 5, [this](ApiCall &call) {
		try {
			const uint32_t type = call.u32(1);
			if (type > image_cursor || call.i32(2) < 0 || call.i32(3) < 0)
				throw error_invalid_parameter;
			call.ret(type == image_bitmap ? copy_bitmap(call[0], call.u32(2), call.u32(3), call.u32(4)) : copy_icon(call[0], call.u32(2), call.u32(3), call.u32(4)));
		} catch (const uint32_t &error) {
			call.fail(error, 0);
		} catch (const std::bad_alloc &) {
			call.fail(error_not_enough_memory, 0);
		}
	});
}

}
