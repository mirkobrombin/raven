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

void NativeDesktop::register_mapped_images(ApiRegistry &registry)
{
	const auto plain = [&registry](std::string_view name) { return registry.find(name)->second; };
	const auto stretch = plain("StretchBlt"), blend = plain("GdiAlphaBlend");
	const auto turned_image = [this](DesktopDC &dc, const DeviceMap &map, const std::array<int32_t, 4> &image, DesktopDC *source, const ImageBox &from,
		uint32_t rop, std::optional<uint32_t> blending) {
		Painter painter(objects, dc);
		const auto *bitmap = source ? objects.bitmap(source->bitmap) : nullptr;
		if (source && !bitmap)
			throw uint32_t(6);
		if (blending && bitmap->depth != 32)
			throw uint32_t(120);
		// The image is read whole before anything is drawn, as it may lie on the same surface.
		std::vector<uint8_t> pixels;
		if (bitmap)
			pixels.assign(bitmap->pixels().begin(), bitmap->pixels().end());
		const size_t stride = bitmap ? bitmap_row_bytes(*bitmap) : 0;
		const auto &brush = selected_brush(objects, dc);
		const int64_t brush_x = int64_t(dc.origin_x) + dc.brush_org_x, brush_y = int64_t(dc.origin_y) + dc.brush_org_y;
		each_turned_pixel(dc, map, image, [&](int64_t x, int64_t y, double u, double v) {
			if (!painter.visible(x, y))
				return;
			const uint32_t present = painter.read(x, y);
			const uint8_t *row = nullptr;
			int64_t column = 0;
			if (bitmap) {
				column = pixel_at(from.x, from.width, u) + source->origin_x;
				const int64_t line = pixel_at(from.y, from.height, v) + source->origin_y;
				if (column < 0 || line < 0 || column >= bitmap->width || line >= bitmap->height)
					return;
				row = pixels.data() + size_t(bitmap->top_down ? line : bitmap->height - 1 - line) * stride;
			}
			uint32_t result = 0;
			if (blending) {
				// BLENDFUNCTION: a constant alpha in the third byte, and AC_SRC_ALPHA in the last for premultiplied pixels with their own.
				const uint32_t constant = *blending >> 16 & 0xff;
				const bool own = *blending >> 24 & 1;
				const auto *pixel = row + size_t(column) * 4;
				const uint32_t alpha = own ? pixel[3] * constant / 255 : constant;
				for (int channel = 0; channel < 3; ++channel) {
					const uint32_t below = present >> (channel * 8) & 0xff;
					result |= std::min((pixel[2 - channel] * constant + below * (255 - alpha)) / 255, 255u) << (channel * 8);
				}
			} else {
				const uint32_t ink = row ? bitmap_color(*bitmap, row, column) : 0;
				const auto pattern = brush_color_at(brush, dc, x - brush_x, y - brush_y);
				const uint32_t paint = pattern.second ? pattern.first : present;
				for (int shift = 0; shift < 24; shift += 8)
					result |= uint32_t(combine_ternary(rop, uint8_t(paint >> shift), uint8_t(ink >> shift), uint8_t(present >> shift))) << shift;
			}
			painter.plot(x, y, result, 13);
		});
		if (painter.changed() && dc.leased)
			drew(dc);
	};
	// BitBlt, PatBlt, StretchBlt and the blends convert the destination by its context and the source by its own, which may be mapped when
	// the destination is not. No transfer reads from a turned context.
	const auto transfer = [this, turned_image](ApiCall &call, const ApiHandler &previous, const ApiHandler &through, uint64_t source_handle,
		const std::array<int32_t, 4> &from, uint64_t operation, bool blending) {
		auto *dc = objects.dc(call[0]);
		auto *source = source_handle ? objects.dc(source_handle) : nullptr;
		if (!dc || (source_handle && !source) || (!dc->mapped && (!source || !source->mapped))) {
			previous(call);
			return;
		}
		const DeviceMap map(*dc);
		const std::array<int32_t, 4> to{call.i32(1), call.i32(2), call.i32(3), call.i32(4)};
		ImageBox origin{from[0], from[1], from[2], from[3]};
		if (source) {
			const DeviceMap source_map(*source);
			if (!source_map.upright)
				throw uint32_t(2004);
			if (source->mapped)
				origin = image_box(source_map, from[0], from[1], from[2], from[3]);
		}
		if (!map.upright) {
			if (source && (!origin.width || !origin.height))
				throw uint32_t(87);
			turned_image(*dc, map, to, source, origin, uint32_t(operation), blending ? std::optional(uint32_t(operation)) : std::nullopt);
			call.ret(1);
			return;
		}
		auto box = dc->mapped ? image_box(map, to[0], to[1], to[2], to[3]) : ImageBox{to[0], to[1], to[2], to[3]};
		if (blending) {
			// A blend never mirrors: both rectangles are taken in order.
			const auto order = [](int32_t &start, int32_t &extent) {
				if (extent < 0) {
					start += extent + 1;
					extent = -extent;
				}
			};
			order(box.x, box.width);
			order(box.y, box.height);
			order(origin.x, origin.width);
			order(origin.y, origin.height);
		}
		auto converted = call.with({call[0], word(box.x), word(box.y), word(box.width), word(box.height), source_handle, word(origin.x), word(origin.y),
			word(origin.width), word(origin.height), operation});
		through(converted);
		call.ret(converted.result);
	};
	registry.wrap("BitBlt", 9, [=](ApiCall &call, const ApiHandler &previous) {
		transfer(call, previous, stretch, uses_source(call.u32(8)) ? call[5] : 0, {call.i32(6), call.i32(7), call.i32(3), call.i32(4)}, call[8], false);
	});
	registry.wrap("StretchBlt", 11, [=](ApiCall &call, const ApiHandler &previous) {
		transfer(call, previous, stretch, uses_source(call.u32(10)) ? call[5] : 0, {call.i32(6), call.i32(7), call.i32(8), call.i32(9)}, call[10], false);
	});
	registry.wrap("PatBlt", 6, [=](ApiCall &call, const ApiHandler &previous) {
		transfer(call, previous, stretch, 0, {0, 0, call.i32(3), call.i32(4)}, call[5], false);
	});
	// AlphaBlend is answered through the registered GdiAlphaBlend.
	registry.wrap("GdiAlphaBlend", 11, [=](ApiCall &call, const ApiHandler &previous) {
		transfer(call, previous, blend, call[5], {call.i32(6), call.i32(7), call.i32(8), call.i32(9)}, call[10], true);
	});
	wrap_mapped(registry, objects, "StretchDIBits", [=, this](MappedDrawing &drawing) {
		auto &call = drawing.call;
		const int64_t lines = std::abs(int64_t(call.i32(8)));
		auto words = drawing.words();
		if (drawing.map.upright) {
			const auto box = image_box(drawing.map, call.i32(1), call.i32(2), call.i32(3), call.i32(4));
			words[1] = word(box.x);
			words[2] = word(box.y);
			words[3] = word(box.width);
			words[4] = word(box.height);
			drawing.answer(drawing.handler, std::move(words));
			call.ret(call.result ? uint64_t(lines) : 0);
			return;
		}
		// A turned one is drawn upright on a surface of its own first, and turned from there.
		const int64_t columns = std::abs(int64_t(call.i32(7)));
		if (!lines || !columns || lines > 16384 || columns > 16384) {
			call.ret(0);
			return;
		}
		DesktopBitmap surface{uint32_t(columns), uint32_t(lines), 32, std::vector<uint8_t>(size_t(columns * lines) * 4)};
		const auto bitmap = objects.add(std::move(surface));
		const auto context = bitmap ? objects.add(DesktopDC{0x10000, 0x10000}) : 0;
		const auto release = [&] {
			if (context) {
				objects.reselect(*objects.dc(context), 0x10000);
				objects.erase(context);
			}
			if (bitmap)
				objects.erase(bitmap);
		};
		if (!context) {
			release();
			throw uint32_t(8);
		}
		try {
			objects.reselect(*objects.dc(context), bitmap);
			words[0] = context;
			words[1] = words[2] = 0;
			words[3] = uint64_t(columns);
			words[4] = uint64_t(lines);
			words[7] = uint64_t(columns);
			words[8] = uint64_t(lines);
			words[12] = rop_srccopy;
			auto upright = call.with(std::move(words));
			drawing.handler(upright);
			if (upright.result)
				turned_image(drawing.dc, drawing.map, {call.i32(1), call.i32(2), call.i32(3), call.i32(4)}, objects.dc(context),
					{call.i32(7) < 0 ? int32_t(columns) - 1 : 0, call.i32(8) < 0 ? int32_t(lines) - 1 : 0, call.i32(7), call.i32(8)}, call.u32(12), std::nullopt);
			call.ret(upright.result ? uint64_t(lines) : 0);
		} catch (...) {
			release();
			throw;
		}
		release();
	});
}

}
