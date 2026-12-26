// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#define GL_GLEXT_PROTOTYPES
#include "opengl_calls.h"
#include "opengl_pixels.h"

#include <EGL/egl.h>
#include <algorithm>
#include <atomic>
#include <iterator>
#include <memory>

namespace raven {

namespace {

// What a pointer among the arguments names.
struct Passed {
	enum Kind : uint8_t {
		// As many values as another argument says, or as many as times when there is none; so many bytes; or addresses and sizes, which are
		// words of the program.
		values, bytes, words,
		// A string that ends with a zero, and one whose length another argument gives when it isn't negative.
		text, label,
		// What a parameter's name takes or a query writes, which only the driver knows.
		some, query,
		// An image, one pixel, or an image of so many bytes. Images are read from the buffer of pixels, when one is bound, and written there.
		image, pixel, image_bytes,
		// An address the driver keeps and gives back.
		address
	};
	uint8_t index = 0;
	Kind kind = values;
	int8_t count = -1;
	// How many values there are for each one counted; below zero, how many counted ones there are for each value.
	int16_t times = 1;
	// The arguments with the format, the type, the width, the height and the depth.
	std::array<int8_t, 5> sides{-1, -1, -1, -1, -1};
};

constexpr uint8_t no_pointer = 0xff;
constexpr size_t most_bytes = 256U << 20, query_room = 128;

// The host's copy of what one pointer names.
struct Room {
	std::vector<uint8_t> bytes;
	const void *data = nullptr;
	uint64_t address = 0;
	size_t element = 1;
	bool written = false;
};

size_t counted(ApiCall &call, const Passed &passed)
{
	size_t count = 1;
	if (passed.count >= 0) {
		if (call.i32(size_t(passed.count)) < 0 && passed.kind != Passed::words && passed.kind != Passed::bytes) return 0;
		count = size_t(call[size_t(passed.count)]);
		if (count > most_bytes) throw std::runtime_error("OpenGL argument exceeds bounds");
	}
	return passed.times < 0 ? count / size_t(-passed.times) : count * size_t(passed.times);
}

uint32_t side(ApiCall &call, const Passed &passed, size_t which, uint32_t otherwise)
{
	return passed.sides[which] < 0 ? otherwise : call.u32(size_t(passed.sides[which]));
}

// What a parameter's name takes is known to the driver alone: as much as can be read of the most any name takes.
std::vector<uint8_t> lenient_input(ApiCall &call, uint64_t address, size_t element)
{
	for (size_t count = 16; count > 1; count /= 2) {
		try {
			auto bytes = call.read(address, count * element);
			bytes.resize(16 * element);
			return bytes;
		} catch (const ApiFault &) {
		}
	}
	auto bytes = call.read(address, element);
	bytes.resize(16 * element);
	return bytes;
}
