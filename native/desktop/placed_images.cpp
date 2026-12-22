#include "api.h"
#include "gdi.h"
#include "metafile_record.h"

#include <algorithm>
#include <cmath>
#include <functional>

// The transfers that choose, for every pixel, whether and how it is copied: by a transparent colour or by a mask. The place an image goes
// to is a parallelogram, which is what a rectangle becomes on a context that turns.

namespace raven {

namespace {

// The corners at the top left, the top right and the bottom left, in device units.
using Place = std::array<std::array<double, 2>, 3>;

Place placed(const DesktopDC &dc, const std::array<std::array<double, 2>, 3> &corners)
{
	const DeviceMap map(dc);
	Place place;
	for (size_t i = 0; i < corners.size(); ++i) {
		const auto [x, y] = corners[i];
		// Straight edges fall on whole pixels, as those of any other rectangle.
		if (map.upright) {
			const auto at = map.point(x, y);
			place[i] = {double(at[0]), double(at[1])};
		} else {
			place[i] = map.exact(x, y);
		}
	}
	return place;
}

Place placed(const DesktopDC &dc, double x, double y, double width, double height)
{
	return placed(dc, {{{x, y}, {x + width, y}, {x, y + height}}});
}

// Calls paint(x, y, column, row) for each pixel of the context whose centre the place covers, with the pixel of an image of that size there.
void each_pixel(const DesktopDC &dc, const Place &place, int32_t width, int32_t height, const std::function<void(int64_t, int64_t, int32_t, int32_t)> &paint)
{
	const Transform unit{place[1][0] - place[0][0], place[1][1] - place[0][1], place[2][0] - place[0][0], place[2][1] - place[0][1], place[0][0], place[0][1]};
	const auto back = inverse(unit);
	if (!back || width <= 0 || height <= 0)
		return;
	const std::array<double, 2> last{place[1][0] + place[2][0] - place[0][0], place[1][1] + place[2][1] - place[0][1]};
	const auto pixel = [](double share, int32_t extent) { return int32_t(std::clamp(std::floor(share * extent), 0.0, double(extent) - 1)); };
	for (const auto &run : polygon_region({{place[0], place[1], last, place[2]}}, true).rectangles())
		for (int32_t row = run.top; row < run.bottom; ++row)
			for (int32_t column = run.left; column < run.right; ++column) {
				const auto at = apply(*back, column + 0.5, row + 0.5);
				paint(int64_t(column) + dc.origin_x, int64_t(row) + dc.origin_y, pixel(at[0], width), pixel(at[1], height));
			}
}

// A colour of a bitmap's memory, blue first, as a COLORREF.
uint32_t color_of(uint32_t pixel)
{
	return (pixel >> 16 & 0xff) | (pixel & 0xff00) | (pixel & 0xff) << 16;
}

uint32_t combine(uint32_t operation, uint32_t pattern, uint32_t source, uint32_t destination)
{
	uint32_t result = 0;
	for (int shift = 0; shift < 24; shift += 8)
		result |= uint32_t(combine_ternary(operation, uint8_t(pattern >> shift), uint8_t(source >> shift), uint8_t(destination >> shift))) << shift;
	return result;
}

}

RecordedImage read_mask(const DesktopObjects &objects, uint64_t handle, int32_t x, int32_t y, int32_t width, int32_t height)
{
	const auto *bitmap = objects.bitmap(handle);
	if (!bitmap)
		throw uint32_t(6);
	if (bitmap->depth != 1 || width < 0 || height < 0 || x < 0 || y < 0 || int64_t(x) + width > bitmap->width || int64_t(y) + height > bitmap->height)
		throw uint32_t(87);
	RecordedImage mask{width, height, {}};
	mask.pixels.reserve(size_t(width) * size_t(height));
	const auto rows = bitmap->pixels();
	const size_t stride = bitmap_row_bytes(*bitmap);
	for (int32_t row = y; row < y + height; ++row) {
		const auto *bits = rows.data() + size_t(bitmap->top_down ? row : int64_t(bitmap->height) - 1 - row) * stride;
		for (int32_t column = x; column < x + width; ++column)
			mask.pixels.push_back(bits[column / 8] & 0x80 >> column % 8 ? 0xffffff : 0);
	}
	return mask;
}
