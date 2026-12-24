#pragma once

#include "graphics/icon_bitmap.h"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace raven {

// What the host pointer shows for a cursor of the program: pictures that follow one another when it moves, or a single one.
struct CursorPicture {
	struct Frame {
		uint32_t width = 0, height = 0, hotspot_x = 0, hotspot_y = 0;
		// Blue, green, red, alpha, the colors premultiplied, as both window systems take them.
		std::vector<uint8_t> pixels;
		uint32_t milliseconds = 0;
	};
	std::vector<Frame> frames;
};

// No window system can invert what lies below a pointer: pixels that would are black, with white beside them where nothing covers it.
CursorPicture::Frame cursor_frame(const IconBitmap &image, uint32_t hotspot_x, uint32_t hotspot_y);

// A picture of a cursor or icon file, or of a cursor resource: the bitmap as a resource holds it, and the hot spot.
struct CursorBits {
	std::span<const uint8_t> bytes;
	uint32_t hotspot_x = 0, hotspot_y = 0;
	bool cursor = false;
};
// The picture of a .cur or .ico file nearest to a size; throws std::runtime_error when the file is broken.
CursorBits cursor_in_file(std::span<const uint8_t> file, uint32_t width, uint32_t height);

// An animated cursor (.ani): the files of its pictures, and which of them shows for how long.
struct AnimatedCursor {
	struct Step {
		uint32_t picture = 0, milliseconds = 0;
	};
	std::vector<std::span<const uint8_t>> pictures;
	std::vector<Step> steps;
};
// Nothing when the bytes are no animated cursor; throws std::runtime_error when they are a broken one.
std::optional<AnimatedCursor> decode_animated_cursor(std::span<const uint8_t> file);

}
