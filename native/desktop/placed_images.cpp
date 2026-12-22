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

void NativeDesktop::register_placed_images(ApiRegistry &registry)
{
	const auto add = [this, &registry](const char *name, uint32_t arguments, const std::function<void(ApiCall &, DesktopDC &)> &body) {
		registry.add(name, arguments, [=, this](ApiCall &call) {
			try {
				auto *dc = objects.dc(call[0]);
				if (!dc)
					throw uint32_t(6);
				body(call, *dc);
				call.ret(1);
			} catch (const uint32_t &error) {
				call.fail(error);
			} catch (const std::bad_alloc &) {
				call.fail(8);
			}
		});
	};
	const auto source_of = [this](uint64_t handle) -> DesktopDC & {
		auto *source = objects.dc(handle);
		if (!source)
			throw uint32_t(6);
		return *source;
	};
	const auto finish = [this](const DesktopDC &dc, const Painter &painter) {
		if (painter.changed() && dc.leased)
			drew(dc);
	};
	// GdiTransparentBlt(dc, x, y, width, height, source, x, y, width, height, color): all but the pixels of the colour. It never mirrors.
	add("GdiTransparentBlt", 11, [=, this](ApiCall &call, DesktopDC &dc) {
		if (call.i32(3) < 0 || call.i32(4) < 0 || call.i32(8) < 0 || call.i32(9) < 0)
			throw uint32_t(87);
		const auto image = read_image(objects, source_of(call[5]), dc, call.i32(6), call.i32(7), call.i32(8), call.i32(9));
		const uint32_t clear = call.u32(10) & 0xffffff;
		Painter painter(objects, dc);
		each_pixel(dc, placed(dc, call.i32(1), call.i32(2), call.i32(3), call.i32(4)), image.width, image.height,
			[&](int64_t x, int64_t y, int32_t column, int32_t row) {
				const auto color = color_of(image.pixels[size_t(row) * size_t(image.width) + size_t(column)]);
				if (color != clear)
					painter.plot(x, y, color, 13);
			});
		finish(dc, painter);
	});
	// msimg32's TransparentBlt is the same under its older name.
	registry.add("TransparentBlt", 11, [&registry](ApiCall &call) { registry.find("GdiTransparentBlt")->second(call); });
	// MaskBlt(dc, x, y, width, height, source, x, y, mask, mask x, mask y, operations): the operation in the low part where the mask is set,
	// and the one whose code is in the high byte where it is not.
	add("MaskBlt", 12, [=, this, &registry](ApiCall &call, DesktopDC &dc) {
		const uint32_t operations = call.u32(11);
		if (!call[8]) {
			auto whole = call.with({call[0], call[1], call[2], call[3], call[4], call[5], call[6], call[7], operations & 0xffffff});
			registry.find("BitBlt")->second(whole);
			if (!whole.result)
				throw uint32_t(87);
			return;
		}
		const auto image = read_image(objects, source_of(call[5]), dc, call.i32(6), call.i32(7), call.i32(3), call.i32(4));
		const auto mask = read_mask(objects, call[8], call.i32(9), call.i32(10), image.width, image.height);
		const auto &brush = selected_brush(objects, dc);
		const int64_t brush_x = int64_t(dc.origin_x) + dc.brush_org_x, brush_y = int64_t(dc.origin_y) + dc.brush_org_y;
		Painter painter(objects, dc);
		each_pixel(dc, placed(dc, call.i32(1), call.i32(2), call.i32(3), call.i32(4)), image.width, image.height,
			[&](int64_t x, int64_t y, int32_t column, int32_t row) {
				if (!painter.visible(x, y))
					return;
				const size_t at = size_t(row) * size_t(image.width) + size_t(column);
				const auto present = painter.read(x, y);
				const auto [ink, paints] = brush_color_at(brush, dc, x - brush_x, y - brush_y);
				painter.plot(x, y, combine(mask.pixels[at] ? operations : operations >> 8, paints ? ink : present, color_of(image.pixels[at]), present), 13);
			});
		finish(dc, painter);
	});
	// PlgBlt(dc, three corners, source, x, y, width, height, mask, mask x, mask y): only where the mask is set, when there is one.
	add("PlgBlt", 10, [=, this](ApiCall &call, DesktopDC &dc) {
		std::array<std::array<double, 2>, 3> corners;
		for (size_t i = 0; i < corners.size(); ++i)
			corners[i] = {double(call.load<int32_t>(call[1] + i * 8)), double(call.load<int32_t>(call[1] + i * 8 + 4))};
		const auto image = read_image(objects, source_of(call[2]), dc, call.i32(3), call.i32(4), call.i32(5), call.i32(6));
		std::optional<RecordedImage> mask;
		if (call[7])
			mask = read_mask(objects, call[7], call.i32(8), call.i32(9), image.width, image.height);
		Painter painter(objects, dc);
		each_pixel(dc, placed(dc, corners), image.width, image.height, [&](int64_t x, int64_t y, int32_t column, int32_t row) {
			const size_t at = size_t(row) * size_t(image.width) + size_t(column);
			if (!mask || mask->pixels[at])
				painter.plot(x, y, color_of(image.pixels[at]), 13);
		});
		finish(dc, painter);
	});
}

}
