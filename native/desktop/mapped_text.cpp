#include "api.h"
#include "gdi.h"
#include "mapped_api.h"

#include <algorithm>
#include <cmath>
#include <cstring>

// Text on mapped contexts. The font is already scaled and turned (see context_font), so the handlers measure and draw in pixels: the places
// they are given are converted to pixels, and what they measured back to logical units.

namespace raven {

namespace {

// Converts what a handler measured in pixels back to logical units, where the guest gets it.
void shrink(const ApiCall &call, uint64_t address, double scale)
{
	if (address && scale > 0)
		call.store<int32_t>(address, int32_t(std::lround(call.load<int32_t>(address) / scale)));
}

// The advances of a run in pixels. Each character starts where its logical position falls, so that the run is as long as it should be.
std::vector<int32_t> scaled_advances(const ApiCall &call, uint64_t address, int32_t count, size_t stride, double scale)
{
	std::vector<int32_t> advances;
	int64_t logical = 0, device = 0;
	for (int32_t i = 0; i < count; ++i) {
		logical += call.load<int32_t>(address + uint64_t(i) * stride);
		const auto next = std::llround(double(logical) * scale);
		advances.push_back(int32_t(next - device));
		device = next;
	}
	return advances;
}

}

void NativeDesktop::register_mapped_text(ApiRegistry &registry)
{
	const auto wrap = [this, &registry](std::string_view name, MappedBody body) { wrap_mapped(registry, objects, name, std::move(body)); };
	for (const auto *name : {"TextOutW", "TextOutA"})
		wrap(name, [](MappedDrawing &drawing) {
			auto &call = drawing.call;
			const auto at = drawing.map.point(call.i32(1), call.i32(2));
			drawing.answer(drawing.handler, {call[0], word(at[0]), word(at[1]), call[3], call[4]});
		});
	// The rectangle of a turned context is filled as the polygon it is, and clips as a region while the text is drawn.
	const auto with_rectangle = [this](MappedDrawing &drawing, size_t options, size_t rectangle, std::vector<uint64_t> words) {
		auto &call = drawing.call;
		auto &dc = drawing.dc;
		if (!words[rectangle] || !(words[options] & 6)) {
			drawing.answer(drawing.handler, std::move(words));
			return;
		}
		const auto rect = read_rectangle(call, words[rectangle]);
		if (drawing.map.upright) {
			words[rectangle] = lend_rectangle(call, drawing.map.box(rect));
			drawing.answer(drawing.handler, std::move(words));
			return;
		}
		auto area = polygon_region({drawing.map.corners(rect)}, true);
		if (words[options] & 2) {
			DesktopBrush brush;
			brush.color = dc.background_color;
			Painter painter(objects, dc);
			for (const auto &box : area.rectangles())
				painter.fill(box.left, box.top, box.right, box.bottom, brush);
			if (painter.changed() && dc.leased)
				drew(dc);
		}
		const bool clipped = words[options] & 4;
		words[options] &= ~uint64_t(6);
		words[rectangle] = 0;
		if (!clipped) {
			drawing.answer(drawing.handler, std::move(words));
			return;
		}
		const auto saved = dc.application_clip;
		if (saved)
			area.combine(area, *saved, 1);
		if (!objects.select_clip(call[0], std::move(area)))
			throw uint32_t(8);
		try {
			drawing.answer(drawing.handler, std::move(words));
		} catch (...) {
			objects.select_clip(call[0], saved);
			throw;
		}
		objects.select_clip(call[0], saved);
	};
	for (const auto *name : {"ExtTextOutW", "ExtTextOutA"})
		wrap(name, [=](MappedDrawing &drawing) {
			auto &call = drawing.call;
			const auto at = drawing.map.point(call.i32(1), call.i32(2));
			auto words = drawing.words();
			words[1] = word(at[0]);
			words[2] = word(at[1]);
			const int32_t count = call.i32(6);
			if (call[7] && count > 0 && count <= 65536) {
				// ETO_PDY gives each character an advance down as well, which the handler skips.
				const bool pairs = call.u32(3) & 0x2000;
				words[3] &= ~uint64_t(0x2000);
				words[7] = lend_values(call, scaled_advances(call, call[7], count, pairs ? 8 : 4, drawing.map.scale_x));
			}
			with_rectangle(drawing, 3, 4, std::move(words));
		});
	// ScriptTextOut(dc, cache, x, y, options, rect, analysis, reserved, reserved, glyphs, count, advances, justified advances, offsets).
	wrap("ScriptTextOut", [=](MappedDrawing &drawing) {
		auto &call = drawing.call;
		const auto at = drawing.map.point(call.i32(2), call.i32(3));
		auto words = drawing.words();
		words[2] = word(at[0]);
		words[3] = word(at[1]);
		const auto advances = call[12] ? call[12] : call[11];
		if (const int32_t count = call.i32(10); advances && count > 0 && count <= 65536) {
			words[11] = lend_values(call, scaled_advances(call, advances, count, 4, drawing.map.scale_x));
			words[12] = 0;
		}
		with_rectangle(drawing, 4, 5, std::move(words));
	});

	// ---- measurements ----
	for (const auto *name : {"GetTextExtentPoint32W", "GetTextExtentPointW", "GetTextExtentPoint32A", "GetTextExtentPointA"})
		wrap(name, [](MappedDrawing &drawing) {
			auto &call = drawing.call;
			drawing.handler(call);
			if (!call.result)
				return;
			shrink(call, call[3], drawing.map.scale_x);
			shrink(call, call[3] + 4, drawing.map.scale_y);
		});
	// GetTextExtentExPoint(dc, text, count, longest extent, how many fit, extents, size).
	for (const auto *name : {"GetTextExtentExPointW", "GetTextExtentExPointA"})
		wrap(name, [](MappedDrawing &drawing) {
