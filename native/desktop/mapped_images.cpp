#include "api.h"
#include "gdi.h"
#include "mapped_api.h"

#include <algorithm>
#include <cmath>
#include <cstring>

// Images on mapped contexts: the transfers between contexts, blends and device-independent bitmaps.

namespace raven {

namespace {

// One edge pair of an image as the handlers take it: from the first pixel, with a negative extent when it runs backwards.
std::array<int32_t, 2> extent_between(int32_t from, int32_t to)
{
	return to >= from ? std::array<int32_t, 2>{from, to - from} : std::array<int32_t, 2>{from - 1, to - from};
}

struct ImageBox {
	int32_t x, y, width, height;
};

ImageBox image_box(const DeviceMap &map, int32_t x, int32_t y, int32_t width, int32_t height)
{
	const auto from = map.point(x, y), to = map.point(double(x) + width, double(y) + height);
	const auto across = extent_between(from[0], to[0]), down = extent_between(from[1], to[1]);
	return {across[0], down[0], across[1], down[1]};
}

// The pixels of a turned image: calls paint(x, y, u, v) for each one of the context whose centre the image covers, with how far across and
// down the image that centre lies, from 0 to 1.
template <typename Paint> void each_turned_pixel(const DesktopDC &dc, const DeviceMap &map, const std::array<int32_t, 4> &image, Paint paint)
{
	const auto [x, y, width, height] = image;
	const auto back = inverse(map.forward);
	if (!back || !width || !height)
		return;
	const DesktopRect rect{x, y, x + width, y + height};
	for (const auto &run : polygon_region({map.corners(rect)}, true).rectangles())
		for (int32_t row = run.top; row < run.bottom; ++row)
			for (int32_t column = run.left; column < run.right; ++column) {
				const auto at = apply(*back, column + 0.5, row + 0.5);
				paint(int64_t(column) + dc.origin_x, int64_t(row) + dc.origin_y, std::clamp((at[0] - x) / width, 0.0, 1.0),
					std::clamp((at[1] - y) / height, 0.0, 1.0));
			}
}

// The place in an extent of pixels, which runs backwards when it is negative, that a share of it falls on.
int64_t pixel_at(int32_t from, int32_t extent, double share)
{
	const auto step = std::min<int64_t>(int64_t(share * std::abs(double(extent))), std::abs(int64_t(extent)) - 1);
	return extent < 0 ? int64_t(from) - step : int64_t(from) + step;
}

bool uses_source(uint32_t rop)
{
	const uint32_t table = rop >> 16 & 0xff;
	return ((table >> 2 ^ table) & 0x33) != 0;
}

}
