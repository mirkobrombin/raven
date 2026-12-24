#include "cursor_picture.h"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace raven {

static uint32_t number(std::span<const uint8_t> bytes, size_t offset, size_t size)
{
	if (offset > bytes.size() || size > bytes.size() - offset)
		throw std::runtime_error("truncated cursor");
	uint32_t result = 0;
	for (size_t index = 0; index < size; ++index)
		result |= uint32_t(bytes[offset + index]) << (index * 8);
	return result;
}

CursorPicture::Frame cursor_frame(const IconBitmap &image, uint32_t hotspot_x, uint32_t hotspot_y)
{
	const auto &color = image.color;
	const size_t count = size_t(color.width) * color.height;
	CursorPicture::Frame frame{color.width, color.height, std::min(hotspot_x, color.width - 1), std::min(hotspot_y, color.height - 1),
		std::vector<uint8_t>(count * 4)};
	const auto inverts = [&](size_t at) {
		return !image.has_alpha && image.and_mask[at] && (color.rgba[at * 4] | color.rgba[at * 4 + 1] | color.rgba[at * 4 + 2]);
	};
	const auto beside_inverted = [&](size_t at) {
		const size_t x = at % color.width, y = at / color.width;
		return (x && inverts(at - 1)) || (x + 1 < color.width && inverts(at + 1)) || (y && inverts(at - color.width)) ||
			(y + 1 < color.height && inverts(at + color.width));
	};
	for (size_t at = 0; at < count; ++at) {
		auto *const pixel = &frame.pixels[at * 4];
		if (inverts(at)) {
			pixel[3] = 255;
		} else if (!image.has_alpha && image.and_mask[at]) {
			if (beside_inverted(at))
				std::fill_n(pixel, 4, uint8_t(255));
		} else {
			const uint32_t alpha = image.has_alpha ? color.rgba[at * 4 + 3] : 255;
			for (size_t channel = 0; channel < 3; ++channel)
				pixel[channel] = uint8_t((color.rgba[at * 4 + 2 - channel] * alpha + 127) / 255);
			pixel[3] = uint8_t(alpha);
		}
	}
	return frame;
}

CursorBits cursor_in_file(std::span<const uint8_t> file, uint32_t width, uint32_t height)
{
	const uint32_t type = number(file, 2, 2), count = number(file, 4, 2);
	if (number(file, 0, 2) || (type != 1 && type != 2) || !count)
		throw std::runtime_error("not a cursor file");
	size_t best = 0;
	uint32_t nearest = std::numeric_limits<uint32_t>::max();
	for (size_t index = 0; index < count; ++index) {
		const size_t entry = 6 + index * 16;
		const uint32_t its_width = number(file, entry, 1) ? number(file, entry, 1) : 256, its_height = number(file, entry + 1, 1) ? number(file, entry + 1, 1) : 256;
		// Without a size to look for, the first picture.
		const uint32_t distance = width && height ? uint32_t(std::abs(int(its_width) - int(width)) + std::abs(int(its_height) - int(height))) : uint32_t(index);
		if (distance < nearest) {
			nearest = distance;
			best = entry;
		}
	}
	const uint32_t size = number(file, best + 8, 4), offset = number(file, best + 12, 4);
	if (!size || offset > file.size() || size > file.size() - offset)
		throw std::runtime_error("truncated cursor file");
	const bool cursor = type == 2;
	return {file.subspan(offset, size), cursor ? number(file, best + 4, 2) : 0, cursor ? number(file, best + 6, 2) : 0, cursor};
}

static bool named(std::span<const uint8_t> bytes, size_t offset, std::string_view name)
{
	return offset <= bytes.size() && bytes.size() - offset >= name.size() && std::equal(name.begin(), name.end(), bytes.begin() + ptrdiff_t(offset));
}

// Calls `each` with the name's place and the contents of every chunk between two places of a RIFF file.
template <typename Each> static void chunks(std::span<const uint8_t> file, size_t from, size_t to, Each each)
{
	while (from + 8 <= to) {
		const uint32_t size = number(file, from + 4, 4);
		if (size > to - from - 8)
			throw std::runtime_error("truncated animated cursor");
		each(from, file.subspan(from + 8, size));
		from += 8 + size_t(size) + (size & 1);
	}
}

std::optional<AnimatedCursor> decode_animated_cursor(std::span<const uint8_t> file)
{
	constexpr uint32_t most_steps = 1024;
	if (!named(file, 0, "RIFF") || !named(file, 8, "ACON"))
		return std::nullopt;
	AnimatedCursor result;
	std::span<const uint8_t> header, rates, order;
	chunks(file, 12, file.size(), [&](size_t at, std::span<const uint8_t> contents) {
		if (named(file, at, "anih"))
			header = contents;
		else if (named(file, at, "rate"))
			rates = contents;
		else if (named(file, at, "seq "))
			order = contents;
		else if (named(file, at, "LIST") && named(contents, 0, "fram"))
			chunks(contents, 4, contents.size(), [&](size_t place, std::span<const uint8_t> picture) {
				if (named(contents, place, "icon"))
					result.pictures.push_back(picture);
			});
	});
	// ANIHEADER: its size, the pictures, the steps, four fields for raw bitmaps, the usual length of a step and the flags, of which the
	// first says that the pictures are cursor files. Lengths are sixtieths of a second.
	const uint32_t steps = number(header, 8, 4), usual = number(header, 28, 4);
	if (!(number(header, 32, 4) & 1) || result.pictures.empty() || !steps || steps > most_steps)
		throw std::runtime_error("unsupported animated cursor");
	for (uint32_t step = 0; step < steps; ++step) {
		const uint32_t picture = order.empty() ? step : number(order, step * 4, 4), length = rates.empty() ? usual : number(rates, step * 4, 4);
		if (picture >= result.pictures.size())
			throw std::runtime_error("animated cursor names a picture it lacks");
		result.steps.push_back({picture, uint32_t(std::clamp<uint64_t>(uint64_t(length) * 1000 / 60, 10, 60000))});
	}
	return result;
}

}
