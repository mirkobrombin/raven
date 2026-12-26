#include "api.h"
#include "gdi.h"
#include "mapping.h"
#include "metafile.h"
#include "nt/api.h"
#ifdef RAVEN_SKIA
#include "graphics/canvas.h"
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

// The smaller state of a context, and what follows from it: text spacing, the miter limit, the stock colours, palettes, visibility and the
// regions painted with the context's own brush.

namespace raven {

namespace {

constexpr uint32_t clr_invalid = 0xffffffff;

#ifdef RAVEN_SKIA
// The path a stroke of the pen covers, as figures that do not cross, whatever the fill mode.
std::vector<Figure> widened(const std::vector<Figure> &figures, const DesktopPen &pen, float miter_limit)
{
	std::vector<float> path, area, simple;
	for (const auto &figure : figures) {
		const bool closed = figure.size() > 2 && figure.front() == figure.back();
		for (size_t i = 0; i < figure.size() - closed; ++i) {
			path.push_back(i ? 1 : 0);
			path.push_back(float(figure[i][0]));
			path.push_back(float(figure[i][1]));
		}
		if (closed)
			path.push_back(4);
	}
	// Round ends and corners, as geometric pens draw them here.
	const float stroke[] = {float(std::max(pen.width, 1)), 2, 2, 2, miter_limit, 0, 0};
	uint32_t fill = 0, simple_fill = 0;
	if (!canvas::widen(path, 1, stroke, area, fill) || !canvas::combine(area, fill, {}, 0, 0, simple, simple_fill))
		throw uint32_t(1003);
	std::vector<Figure> result;
	const auto point = [&](size_t at) { return std::array<double, 2>{simple.at(at), simple.at(at + 1)}; };
	for (size_t at = 0; at < simple.size();) {
		const auto verb = int(simple[at++]);
		if (verb == 0) {
			result.push_back({point(at)});
			at += 2;
		} else if (verb == 4) {
			if (!result.empty())
				result.back().push_back(result.back().front());
		} else if (result.empty()) {
			throw uint32_t(1003);
		} else if (verb == 1) {
			result.back().push_back(point(at));
			at += 2;
		} else {
			auto &figure = result.back();
			const auto from = figure.back();
			Figure curve{from};
			if (verb == 2) {
				// A quadratic curve as the cubic one it is.
				const auto middle = point(at), end = point(at + 2);
				curve.push_back({(from[0] + 2 * middle[0]) / 3, (from[1] + 2 * middle[1]) / 3});
				curve.push_back({(end[0] + 2 * middle[0]) / 3, (end[1] + 2 * middle[1]) / 3});
				curve.push_back(end);
				at += 4;
			} else {
				for (int i = 0; i < 3; ++i, at += 2)
					curve.push_back(point(at));
			}
			const auto lines = flatten_curves(curve);
			figure.insert(figure.end(), lines.begin() + 1, lines.end());
		}
	}
	for (auto &figure : result)
		if (figure.size() > 1 && figure.front() != figure.back())
			figure.push_back(figure.front());
	return result;
}
#endif

}

void NativeDesktop::register_context_api(ApiRegistry &registry)
{
	const auto on_context = [this](ApiCall &call, const std::function<void(DesktopDC &)> &body, uint64_t failure = 0) {
		try {
			auto *dc = objects.dc(call[0]);
			if (!dc)
				throw uint32_t(6);
			body(*dc);
		} catch (const uint32_t &error) {
			call.fail(error, failure);
		} catch (const std::bad_alloc &) {
			call.fail(8, failure);
		}
	};
	const auto on_palette = [this](ApiCall &call, const std::function<void(DesktopPalette &)> &body) {
		if (auto *palette = objects.palette(call[0]))
			body(*palette);
		else
			call.fail(6);
	};

	// ---- text spacing ----
	registry.add("SetTextCharacterExtra", 2, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) { call.ret(uint32_t(std::exchange(dc.spacing.character, call.i32(1)))); }, 0x80000000);
	});
	registry.add("GetTextCharacterExtra", 1, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) { call.ret(uint32_t(dc.spacing.character)); }, 0x80000000);
	});
	// SetTextJustification(dc, width, spaces): no spaces, or no width, ends it.
	registry.add("SetTextJustification", 3, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			dc.spacing.breaks_width = call.i32(2) ? call.i32(1) : 0;
			dc.spacing.breaks = call.i32(1) ? call.i32(2) : 0;
			call.ret(1);
		});
	});
	// The aspect ratio of raster fonts, which are all taken: the flags are kept by nothing that draws.
	registry.add("SetMapperFlags", 2, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &) {
			if (call.u32(1) & ~1U)
				throw uint32_t(87);
			call.ret(0);
		}, clr_invalid);
	});
	registry.add("GetAspectRatioFilterEx", 2, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &) {
			call.store<uint64_t>(call[1], 0);
			call.ret(1);
		});
	});

	// ---- pens and paths ----
	registry.add("GetMiterLimit", 2, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			call.store<float>(call[1], dc.miter_limit);
			call.ret(1);
		});
	});
	registry.add("SetMiterLimit", 3, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			const auto limit = std::bit_cast<float>(call.u32(1));
			if (!(limit >= 1))
				throw uint32_t(87);
			if (call[2])
				call.store<float>(call[2], dc.miter_limit);
			dc.miter_limit = limit;
			call.ret(1);
		});
	});
	registry.add("WidenPath", 1, [=, this](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			const auto &pen = selected_pen(objects, dc);
			if (!dc.path || dc.path->open || (!pen.geometric && pen.width <= 1))
				throw uint32_t(1003);
#ifdef RAVEN_SKIA
			dc.path->figures = widened(dc.path->figures, pen, dc.miter_limit);
			call.ret(1);
#else
			throw uint32_t(120);
#endif
		});
	});

	// ---- what the context has ----
	registry.add("GetDCBrushColor", 1, [=, this](ApiCall &call) {
		on_context(call, [&](DesktopDC &) { call.ret(objects.brush(desktop_stock_brush + 6)->color); }, clr_invalid);
	});
	registry.add("GetDCPenColor", 1, [=, this](ApiCall &call) {
		on_context(call, [&](DesktopDC &) { call.ret(objects.pen(desktop_stock_pen + 3)->color); }, clr_invalid);
	});
	// Where the context starts on the screen: a window's client area, or nothing for a surface in memory.
	registry.add("GetDCOrgEx", 2, [=, this](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			int32_t x = 0, y = 0;
			if (const auto *root = dc.window ? std::as_const(objects).window(objects.window_root(dc.window)) : nullptr) {
				x = root->outer.left + dc.origin_x - dc.user_dx;
				y = root->outer.top + dc.origin_y - dc.user_dy;
			}
			call.store<int32_t>(call[1], x);
			call.store<int32_t>(call[1] + 4, y);
			call.ret(1);
		});
	});
	registry.add("PtVisible", 3, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			const auto at = DeviceMap(dc).point(call.i32(1), call.i32(2));
			call.ret(dc.contains(int64_t(at[0]) + dc.origin_x, int64_t(at[1]) + dc.origin_y));
		}, clr_invalid);
	});
	// ---- the meta region, and the rectangle drawn in ----
	registry.add("SetMetaRgn", 1, [=, this](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			objects.fold_clip(dc);
			call.ret(dc.meta_clip ? dc.meta_clip->complexity() : 2);
		});
	});
	registry.add("GetMetaRgn", 2, [=, this](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (!objects.region(call[1]))
				throw uint32_t(6);
			if (dc.meta_clip && !objects.replace_region(call[1], *dc.meta_clip))
				throw uint32_t(8);
			call.ret(dc.meta_clip ? 1 : 0);
		});
	});
	constexpr uint32_t dcb_reset = 1, dcb_accumulate = 2, dcb_set = 3, dcb_enable = 4, dcb_disable = 8;
	const auto undrawn = [](const DesktopDC &dc) { return dc.drawn.left >= dc.drawn.right || dc.drawn.top >= dc.drawn.bottom; };
	registry.add("GetBoundsRect", 3, [=, this](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (!call[1])
				throw uint32_t(87);
			const bool empty = undrawn(dc);
			DesktopRect box{};
			if (!empty) {
				box = dc.drawn;
				if (const auto *bitmap = objects.bitmap(dc.bitmap)) {
					const int32_t dx = dc.origin_x - dc.user_dx, dy = dc.origin_y - dc.user_dy;
					box = {std::max(box.left, -dx), std::max(box.top, -dy), std::min(box.right, int32_t(bitmap->width) - dx),
						std::min(box.bottom, int32_t(bitmap->height) - dy)};
				}
				box = dc.mapped ? DeviceMap(dc).logical_box(box) :
					DesktopRect{box.left - dc.user_dx, box.top - dc.user_dy, box.right - dc.user_dx, box.bottom - dc.user_dy};
			}
			const std::array<int32_t, 4> edges{box.left, box.top, box.right, box.bottom};
			for (size_t i = 0; i < edges.size(); ++i)
				call.store<int32_t>(call[1] + i * 4, edges[i]);
			if (call.u32(2) & dcb_reset)
				dc.drawn = {};
			call.ret(empty ? dcb_reset : dcb_set);
		});
	});
	registry.add("SetBoundsRect", 3, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			const uint32_t flags = call.u32(2);
			const uint32_t previous = (dc.accumulates ? dcb_enable : dcb_disable) | (undrawn(dc) ? dcb_reset : dcb_set);
			if (flags & dcb_reset)
				dc.drawn = {};
			if ((flags & dcb_accumulate) && call[1]) {
				std::array<int32_t, 4> edges;
				for (size_t i = 0; i < edges.size(); ++i)
					edges[i] = call.load<int32_t>(call[1] + i * 4);
				const DesktopRect box{edges[0], edges[1], edges[2], edges[3]};
				dc.gather(dc.mapped ? DeviceMap(dc).box(box) :
					DesktopRect{box.left + dc.user_dx, box.top + dc.user_dy, box.right + dc.user_dx, box.bottom + dc.user_dy});
			}
			if (flags & (dcb_enable | dcb_disable))
				dc.accumulates = !(flags & dcb_disable);
			call.ret(previous);
		});
	});
	registry.add("GetColorAdjustment", 2, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			for (size_t i = 0; i < dc.color_adjustment.size(); ++i)
				call.store<uint16_t>(call[1] + i * 2, dc.color_adjustment[i]);
			call.ret(1);
		});
	});
	registry.add("SetColorAdjustment", 2, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (!call[1] || call.load<uint16_t>(call[1]) != sizeof dc.color_adjustment)
				throw uint32_t(87);
			for (size_t i = 0; i < dc.color_adjustment.size(); ++i)
				dc.color_adjustment[i] = call.load<uint16_t>(call[1] + i * 2);
			call.ret(1);
		});
	});
	// MirrorRgn(window, region): the region as the window shows it when its layout runs from right to left.
	registry.add("MirrorRgn", 2, [=, this](ApiCall &call) {
		const auto *window = std::as_const(objects).window(call[0]);
		const auto *region = objects.region(call[1]);
		if (!window || !region) {
			call.fail(window ? 6 : 1400);
			return;
		}
		const int32_t width = window->outer.right - window->outer.left;
		DesktopRegion mirrored;
		for (const auto &area : region->rectangles())
			mirrored.add({width - area.right, area.top, width - area.left, area.bottom});
		call.ret(objects.replace_region(call[1], std::move(mirrored)));
	});
	registry.add("SetPixelV", 4, [=, this](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			const auto at = DeviceMap(dc).point(call.i32(1), call.i32(2));
			Painter painter(objects, dc);
			painter.plot(int64_t(at[0]) + dc.origin_x, int64_t(at[1]) + dc.origin_y, call.u32(3) & 0xffffff);
			if (painter.changed() && dc.leased)
				drew(dc);
			call.ret(1);
		});
	});
	// PaintRgn fills with the brush selected, and InvertRgn turns the pixels over, which is how any brush draws in R2_NOT.
	registry.add("PaintRgn", 2, [=, &registry](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			auto fill = call.with({call[0], call[1], dc.brush});
			registry.handler("FillRgn")(fill);
			call.ret(fill.result);
		});
	});
	registry.add("InvertRgn", 2, [=, &registry](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			const auto record = [&](uint32_t mode) {
				RecordFields fields;
				if (dc.recorder && dc.recorder->enhanced)
					dc.recorder->add(emr_setrop2, fields.u32(mode));
			};
			const auto mode = std::exchange(dc.rop2, 6);
			record(6);
			auto fill = call.with({call[0], call[1], desktop_stock_brush + 4});
			registry.handler("FillRgn")(fill);
			dc.rop2 = mode;
			record(mode);
			call.ret(fill.result);
		});
	});

	// ---- palettes ----
	registry.add("SetPaletteEntries", 4, [=](ApiCall &call) {
		on_palette(call, [&](DesktopPalette &palette) {
			const size_t start = call.u32(1), total = palette.entries.size(), count = start < total ? std::min<size_t>(call.u32(2), total - start) : 0;
			for (size_t i = 0; i < count; ++i)
				palette.entries[start + i] = call.load<uint32_t>(call[3] + i * 4) & 0xffffff;
			call.ret(count);
		});
	});
	// Colours are never drawn through a palette of the screen here, so an animation changes the entries alone.
	registry.add("AnimatePalette", 4, [=](ApiCall &call) {
		on_palette(call, [&](DesktopPalette &palette) {
			const size_t start = call.u32(1), total = palette.entries.size(), count = start < total ? std::min<size_t>(call.u32(2), total - start) : 0;
			for (size_t i = 0; i < count; ++i)
				palette.entries[start + i] = call.load<uint32_t>(call[3] + i * 4) & 0xffffff;
			call.ret(1);
		});
	});
	registry.add("ResizePalette", 2, [=](ApiCall &call) {
		on_palette(call, [&](DesktopPalette &palette) {
			if (!call.u32(1) || call.u32(1) > 1024) {
				call.fail(87);
				return;
			}
			palette.entries.resize(call.u32(1));
			call.ret(1);
		});
	});
	registry.add("UpdateColors", 1, [=](ApiCall &call) { on_context(call, [&](DesktopDC &) { call.ret(1); }); });
	// The screen has true colours and no palette.
	registry.add("GetSystemPaletteEntries", 4, [=](ApiCall &call) { on_context(call, [&](DesktopDC &) { call.ret(0); }); });
	registry.add("SetSystemPaletteUse", 2, [=](ApiCall &call) { on_context(call, [&](DesktopDC &) { call.ret(0); }); });
	registry.add("GdiGradientFill", 6, [&registry](ApiCall &call) { registry.handler("GradientFill")(call); });
}

}
