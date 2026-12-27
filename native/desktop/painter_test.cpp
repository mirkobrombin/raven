#include "desktop/gdi.h"

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

// The pixels the painter writes in whole rows and lines are those of the plain rules, one pixel at a time.

static void check(bool value, const char *message)
{
	if (!value)
		throw std::runtime_error(message);
}

static constexpr int32_t wide = 53, high = 41;

struct Surface {
	raven::DesktopObjects objects;
	uint64_t bitmap = objects.add(raven::DesktopBitmap{uint32_t(wide), uint32_t(high), 32, std::vector<uint8_t>(size_t(wide) * high * 4, 0x5a)});
	uint64_t context = objects.add(raven::DesktopDC{bitmap, bitmap});
	const std::vector<uint8_t> &bits() { return objects.bitmap(bitmap)->bits; }
	void clear() { std::fill(objects.bitmap(bitmap)->bits.begin(), objects.bitmap(bitmap)->bits.end(), uint8_t(0x5a)); }
};

// The line of one pixel after another, each inside the area alone.
static void walk(std::vector<uint8_t> &bits, const raven::DesktopRect &area, int64_t x0, int64_t y0, int64_t x1, int64_t y1, bool include_end)
{
	const int64_t dx = std::llabs(x1 - x0), dy = std::llabs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
	int64_t error = dx - dy;
	for (int64_t count = std::max(dx, dy) + include_end; count > 0; --count) {
		if (x0 >= area.left && x0 < area.right && y0 >= area.top && y0 < area.bottom) {
			const uint8_t pixel[4] = {0x33, 0x22, 0x11, 0};
			std::copy(pixel, pixel + 4, bits.begin() + (y0 * wide + x0) * 4);
		}
		const int64_t twice = 2 * error;
		if (twice > -dy || (twice == -dy && sx < 0))
			error -= dy, x0 += sx;
		if (twice < dx || (twice == dx && sy < 0))
			error += dx, y0 += sy;
	}
}

static void lines(Surface &surface, const raven::DesktopRect &area)
{
	const raven::DesktopPen pen{0x332211};
	uint32_t seed = 7;
	const auto next = [&seed](int32_t below) { return int32_t((seed = seed * 1103515245 + 12345) >> 8) % below; };
	for (int round = 0; round < 6000; ++round) {
		// Short lines meet every tie; long ones begin and end far outside.
		const int32_t reach = round % 3 ? 60 : 5000;
		const int64_t x0 = next(2 * reach) - reach / 2, y0 = next(2 * reach) - reach / 2, x1 = next(2 * reach) - reach / 2, y1 = round % 7 ? next(2 * reach) - reach / 2 : y0;
		const bool include_end = round & 1;
		surface.clear();
		auto expected = surface.bits();
		walk(expected, area, x0, y0, x1, y1, include_end);
		raven::Painter painter(surface.objects, *surface.objects.dc(surface.context));
		raven::Painter::Stroke stroke;
		painter.line(x0, y0, x1, y1, pen, include_end, stroke);
		check(surface.bits() == expected, "a line has other pixels");
		check(painter.changed() == (expected != std::vector<uint8_t>(expected.size(), 0x5a)), "a line says something else of its pixels");
	}
}

static void tints(Surface &surface)
{
	std::vector<uint8_t> coverage(size_t(wide) * high);
	for (size_t at = 0; at < coverage.size(); ++at)
		coverage[at] = at % 11 < 5 ? 0 : uint8_t(at * 37 % 256);
	for (const uint32_t color : {0x000000U, 0xffffffU, 0x1080f0U}) {
		surface.clear();
		auto &bits = surface.objects.bitmap(surface.bitmap)->bits;
		for (size_t at = 0; at < bits.size(); ++at)
			bits[at] = uint8_t(at * 13 + at / 256);
		auto expected = bits;
		const raven::DesktopRect area{3, 2, wide - 4, high - 1};
		const uint32_t ink[3] = {color >> 16 & 255, color >> 8 & 255, color & 255};
		for (int32_t y = area.top; y < area.bottom; ++y)
			for (int32_t x = area.left; x < area.right; ++x) {
				uint32_t alpha = coverage[size_t(y) * wide + size_t(x)];
				if (!alpha)
					continue;
				if (alpha >= 250)
					alpha = 255;
				auto *pixel = &expected[(size_t(y) * wide + size_t(x)) * 4];
				for (size_t channel = 0; channel < 3; ++channel)
					pixel[channel] = uint8_t((ink[channel] * alpha + pixel[channel] * (255 - alpha) + 127) / 255);
				pixel[3] = 0;
			}
		raven::Painter painter(surface.objects, *surface.objects.dc(surface.context));
		painter.tint(area, color, [&](int64_t y) { return coverage.data() + size_t(y) * wide + size_t(area.left); });
		check(bits == expected, "a color laid over the surface has other pixels");
	}
}

int main()
{
	try {
		Surface surface;
		lines(surface, {0, 0, wide, high});
		raven::DesktopRegion clip;
		clip.add({9, 7, 40, 30});
		surface.objects.dc(surface.context)->application_clip = clip;
		lines(surface, {9, 7, 40, 30});
		surface.objects.dc(surface.context)->application_clip.reset();
		tints(surface);
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
	return 0;
}
