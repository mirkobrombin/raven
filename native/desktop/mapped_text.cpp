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
			auto &call = drawing.call;
			auto words = drawing.words();
			if (call.i32(3) > 0)
				words[3] = word(int32_t(std::min(double(call.i32(3)) * drawing.map.scale_x, double(INT32_MAX))));
			drawing.answer(drawing.handler, std::move(words));
			if (!call.result)
				return;
			for (int32_t i = 0; call[5] && i < call.i32(2); ++i)
				shrink(call, call[5] + uint64_t(i) * 4, drawing.map.scale_x);
			shrink(call, call[6], drawing.map.scale_x);
			shrink(call, call[6] + 4, drawing.map.scale_y);
		});
	// TEXTMETRIC starts with its heights, then the average and the largest width; the overhang comes after the weight.
	const auto shrink_metrics = [](MappedDrawing &drawing, uint64_t address) {
		for (const uint64_t field : {0, 4, 8, 12, 16})
			shrink(drawing.call, address + field, drawing.map.scale_y);
		for (const uint64_t field : {20, 24, 32})
			shrink(drawing.call, address + field, drawing.map.scale_x);
	};
	for (const auto *name : {"GetTextMetricsW", "GetTextMetricsA"})
		wrap(name, [=](MappedDrawing &drawing) {
			drawing.handler(drawing.call);
			if (drawing.call.result)
				shrink_metrics(drawing, drawing.call[1]);
		});
	// OUTLINETEXTMETRIC holds a TEXTMETRIC at 4 and, from 100 to 196, the measures of the face, those along x listed here.
	wrap("GetOutlineTextMetricsW", [=](MappedDrawing &drawing) {
		auto &call = drawing.call;
		drawing.handler(call);
		if (!call[2] || call.result < 200)
			return;
		shrink_metrics(drawing, call[2] + 4);
		for (uint64_t field = 100; field < 200; field += 4) {
			const bool across = field == 120 || field == 128 || field == 152 || field == 160 || field == 168 || field == 176;
			if (field != 148)
				shrink(call, call[2] + field, across ? drawing.map.scale_x : drawing.map.scale_y);
		}
	});
	// Widths of a range of characters, or of a count of glyphs, in the last argument: one number each, or three for the ABC widths.
	struct Widths {
		const char *name;
		uint32_t numbers;
		bool range;
	};
	for (const auto &widths : {Widths{"GetCharWidthW", 1, true}, Widths{"GetCharWidth32W", 1, true}, Widths{"GetCharWidthA", 1, true}, Widths{"GetCharWidth32A", 1, true}, Widths{"GetCharABCWidthsW", 3, true}, Widths{"GetCharABCWidthsA", 3, true},
			Widths{"GetCharWidthI", 1, false}, Widths{"GetCharABCWidthsI", 3, false}})
		wrap(widths.name, [widths](MappedDrawing &drawing) {
			auto &call = drawing.call;
			drawing.handler(call);
			if (!call.result)
				return;
			const uint64_t count = widths.range ? uint64_t(call.u32(2)) - call.u32(1) + 1 : call.u32(2), address = call[widths.range ? 3 : 4];
			for (uint64_t i = 0; i < count * widths.numbers; ++i)
				shrink(call, address + i * 4, drawing.map.scale_x);
		});
	// GetCharacterPlacement(dc, text, count, longest extent, GCP_RESULTS, flags): the advances and caret positions are in the results.
	for (const auto *name : {"GetCharacterPlacementW", "GetCharacterPlacementA"})
		wrap(name, [](MappedDrawing &drawing) {
			auto &call = drawing.call;
			auto words = drawing.words();
			if (call.i32(3) > 0)
				words[3] = word(int32_t(std::min(double(call.i32(3)) * drawing.map.scale_x, double(INT32_MAX))));
			drawing.answer(drawing.handler, std::move(words));
			if (!call.result)
				return;
			if (call[4]) {
				const size_t width = call.pointer_width(), first = width == 8 ? 8 : 4;
				const auto count = call.load<uint32_t>(call[4] + first + 6 * width);
				for (const size_t field : {2, 3})
					if (const auto values = call.load_pointer(call[4] + first + field * width))
						for (uint32_t i = 0; i < count; ++i)
							shrink(call, values + uint64_t(i) * 4, drawing.map.scale_x);
			}
			const auto across = uint32_t(std::lround((call.result & 0xffff) / drawing.map.scale_x)), down = uint32_t(std::lround((call.result >> 16 & 0xffff) / drawing.map.scale_y));
			call.ret((down << 16) | (across & 0xffff));
		});
	wrap("GdiGetCharDimensions", [=](MappedDrawing &drawing) {
		auto &call = drawing.call;
		drawing.handler(call);
		if (!call.result)
			return;
		if (call[1])
			shrink_metrics(drawing, call[1]);
		shrink(call, call[2], drawing.map.scale_y);
		call.ret(uint64_t(std::max<long>(1, std::lround(double(call.result) / drawing.map.scale_x))));
	});
}

}
