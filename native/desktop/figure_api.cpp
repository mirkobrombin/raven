#include "api.h"
#include "gdi.h"
#include "nt/api.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>
#include <utility>

// The figures of GDI made of curves or of several polygons, drawn with the pen and brush of a context or recorded in its open path.

namespace raven {

namespace {

Figure read_figure(const ApiCall &call, uint64_t address, uint32_t count)
{
	if (count > 65536)
		throw uint32_t(87);
	Figure figure;
	figure.reserve(count);
	const auto bytes = call.read(address, size_t(count) * 8);
	for (size_t i = 0; i < count; ++i) {
		std::array<int32_t, 2> point;
		std::memcpy(point.data(), bytes.data() + i * 8, 8);
		figure.push_back({double(point[0]), double(point[1])});
	}
	return figure;
}

std::vector<std::pair<int32_t, int32_t>> rounded(const Figure &figure)
{
	std::vector<std::pair<int32_t, int32_t>> points;
	points.reserve(figure.size());
	for (const auto &point : figure) {
		const std::pair<int32_t, int32_t> next{int32_t(std::lround(point[0])), int32_t(std::lround(point[1]))};
		if (points.empty() || points.back() != next)
			points.push_back(next);
	}
	return points;
}

}

Figure elliptical_figure(double left, double top, double right, double bottom, std::array<double, 2> from, std::array<double, 2> to, bool clockwise)
{
	const double rx = (right - left) / 2, ry = (bottom - top) / 2;
	if (rx <= 0 || ry <= 0)
		return {};
	const double cx = left + rx, cy = top + ry;
	const auto angle = [&](const std::array<double, 2> &point) { return std::atan2((cy - point[1]) / ry, (point[0] - cx) / rx); };
	const double start = angle(from), turn = clockwise ? -1 : 1;
	double sweep = (angle(to) - start) * turn;
	if (sweep <= 0)
		sweep += 2 * std::numbers::pi;
	return arc_figure(cx, cy, rx, ry, start, sweep * turn);
}

void NativeDesktop::register_figure_api(ApiRegistry &registry)
{
	// Runs a drawing handler on its context, translating thrown Windows errors into last-error and the failure value.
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
	// Records an open figure or strokes it with the pen; drawing to the current position moves it to the end of the figure.
	const auto stroke = [this](DesktopDC &dc, const Figure &figure, bool moves) {
		if (!record_figure(dc, figure, false)) {
			Painter painter(objects, dc);
			painter.polyline(rounded(figure), selected_pen(objects, dc), false);
			if (painter.changed() && dc.leased)
				drew(dc);
		}
		if (moves) {
			dc.position_x = int32_t(std::lround(figure.back()[0]));
			dc.position_y = int32_t(std::lround(figure.back()[1]));
		}
	};
	// PolyBezier starts at its first point and PolyBezierTo at the current position; every three points after that are one curve.
	registry.add("PolyBezier", 3, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (call.u32(2) < 4 || call.u32(2) % 3 != 1)
				throw uint32_t(87);
			stroke(dc, flatten_curves(read_figure(call, call[1], call.u32(2))), false);
			call.ret(1);
		});
	});
	registry.add("PolyBezierTo", 3, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (!call.u32(2) || call.u32(2) % 3)
				throw uint32_t(87);
			auto points = read_figure(call, call[1], call.u32(2));
			points.insert(points.begin(), {double(dc.position_x), double(dc.position_y)});
			stroke(dc, flatten_curves(points), true);
			call.ret(1);
		});
	});
	registry.add("GetArcDirection", 1, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) { call.ret(dc.arc_direction); });
	});
	registry.add("SetArcDirection", 2, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (call.u32(1) != 1 && call.u32(1) != 2)
				throw uint32_t(87);
			call.ret(std::exchange(dc.arc_direction, call.u32(1)));
		});
	});
	// Arc, ArcTo, Chord and Pie(dc, left, top, right, bottom, start x, start y, end x, end y): the part of the ellipse in the rectangle
	// between the rays from its centre through the start and the end point, in the arc direction of the context.
	const auto elliptical = [](const ApiCall &call, const DesktopDC &dc) {
		const auto [left, right] = std::minmax({call.i32(1), call.i32(3)});
		const auto [top, bottom] = std::minmax({call.i32(2), call.i32(4)});
		// The right and bottom edges are not part of the rectangle.
		return elliptical_figure(left, top, double(right) - 1, double(bottom) - 1, {double(call.i32(5)), double(call.i32(6))},
			{double(call.i32(7)), double(call.i32(8))}, dc.arc_direction == 2);
	};
	registry.add("Arc", 9, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (const auto figure = elliptical(call, dc); !figure.empty())
				stroke(dc, figure, false);
			call.ret(1);
		});
	});
	registry.add("ArcTo", 9, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (auto figure = elliptical(call, dc); !figure.empty()) {
				figure.insert(figure.begin(), {double(dc.position_x), double(dc.position_y)});
				stroke(dc, figure, true);
			}
			call.ret(1);
		});
	});
	// Records closed figures, or fills them together with the brush as the polygon fill mode says and outlines each with the pen.
	const auto enclose = [this](DesktopDC &dc, const std::vector<Figure> &figures) {
		if (dc.path && dc.path->open) {
			for (const auto &figure : figures)
				record_figure(dc, figure, true);
			return;
		}
		Painter painter(objects, dc);
		const auto &brush = selected_brush(objects, dc);
		if (!brush.hollow)
			for (const auto &box : polygon_region(figures, dc.poly_fill != 2).rectangles())
				painter.fill(box.left, box.top, box.right, box.bottom, brush);
		for (const auto &figure : figures)
			painter.polyline(rounded(figure), selected_pen(objects, dc), true);
		if (painter.changed() && dc.leased)
			drew(dc);
	};
	registry.add("Chord", 9, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (const auto figure = elliptical(call, dc); !figure.empty())
				enclose(dc, {figure});
			call.ret(1);
		});
	});
	registry.add("Pie", 9, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (auto figure = elliptical(call, dc); !figure.empty()) {
				figure.push_back({(double(call.i32(1)) + call.i32(3) - 1) / 2, (double(call.i32(2)) + call.i32(4) - 1) / 2});
				enclose(dc, {figure});
			}
			call.ret(1);
		});
	});
	// AngleArc(dc, x, y, radius, start, sweep): a line from the current position to the start of the arc, then the arc, counterclockwise
	// for a positive sweep whatever the arc direction. The two angles are floats in degrees.
	registry.add("AngleArc", 6, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			const double start = std::bit_cast<float>(call.u32(4)), sweep = std::bit_cast<float>(call.u32(5));
			if (call.i32(3) < 0 || !std::isfinite(start) || !std::isfinite(sweep))
				throw uint32_t(87);
			const double radius = call.i32(3), radian = std::numbers::pi / 180;
			auto figure = arc_figure(call.i32(1), call.i32(2), radius, radius, start * radian, sweep * radian);
			figure.insert(figure.begin(), {double(dc.position_x), double(dc.position_y)});
			stroke(dc, figure, true);
			call.ret(1);
		});
	});
	// The polygons of PolyPolygon and CreatePolyPolygonRgn: their points one after the other, and how many each has.
	const auto read_polygons = [](const ApiCall &call, uint64_t points, uint64_t counts, uint32_t polygons) {
		if (!polygons || polygons > 65536)
			throw uint32_t(87);
		std::vector<Figure> figures;
		for (uint32_t i = 0; i < polygons; ++i) {
			const auto count = call.load<uint32_t>(counts + uint64_t(i) * 4);
			if (count < 2)
				throw uint32_t(87);
			figures.push_back(read_figure(call, points, count));
			points += uint64_t(count) * 8;
		}
		return figures;
	};
	registry.add("PolyPolygon", 4, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			enclose(dc, read_polygons(call, call[1], call[2], call.u32(3)));
			call.ret(1);
		});
	});
	registry.add("CreatePolyPolygonRgn", 4, [=, this](ApiCall &call) {
		try {
			if (call.u32(3) != 1 && call.u32(3) != 2)
				throw uint32_t(87);
			const auto handle = objects.add(polygon_region(read_polygons(call, call[0], call[1], call.u32(2)), call.u32(3) == 1));
			if (!handle)
				throw uint32_t(8);
			call.ret(handle);
		} catch (const uint32_t &error) {
			call.fail(error);
		}
	});
	// ExtFloodFill(dc, x, y, color, type): fills with the brush from a point, over every pixel joined to it that does not have the color
	// (FLOODFILLBORDER, 0) or that has it (FLOODFILLSURFACE, 1). FloodFill is the first.
	const auto flood = [this](DesktopDC &dc, int64_t x, int64_t y, uint32_t color, bool surface) {
		Painter painter(objects, dc);
		const int64_t width = painter.bitmap.width, height = painter.bitmap.height;
		const auto inside = [&](int64_t px, int64_t py) { return painter.visible(px, py) && (painter.read(px, py) == color) == surface; };
		x += dc.origin_x;
		y += dc.origin_y;
		if (!inside(x, y))
			throw uint32_t(87);
		// The runs are found before any is filled, as the brush may paint the very color the fill looks for.
		std::vector<bool> taken(size_t(width * height));
		std::vector<std::pair<int64_t, int64_t>> pending{{x, y}};
		std::vector<DesktopRect> runs;
		while (!pending.empty()) {
			const auto [px, py] = pending.back();
			pending.pop_back();
			if (taken[size_t(py * width + px)])
				continue;
			int64_t left = px, right = px + 1;
			while (inside(left - 1, py)) --left;
			while (inside(right, py)) ++right;
			for (int64_t at = left; at < right; ++at) {
				taken[size_t(py * width + at)] = true;
				for (const int64_t next : {py - 1, py + 1})
					if (inside(at, next) && !taken[size_t(next * width + at)] && (at == left || !inside(at - 1, next)))
						pending.push_back({at, next});
			}
			runs.push_back({int32_t(left), int32_t(py), int32_t(right), int32_t(py + 1)});
		}
		for (const auto &run : runs)
			painter.fill(int64_t(run.left) - dc.origin_x, int64_t(run.top) - dc.origin_y, int64_t(run.right) - dc.origin_x,
				int64_t(run.bottom) - dc.origin_y, selected_brush(objects, dc));
		if (painter.changed() && dc.leased)
			drew(dc);
	};
	registry.add("ExtFloodFill", 5, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (call.u32(4) > 1)
				throw uint32_t(87);
			flood(dc, call.i32(1), call.i32(2), call.u32(3) & 0xffffff, call.u32(4) == 1);
			call.ret(1);
		});
	});
	registry.add("FloodFill", 4, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			flood(dc, call.i32(1), call.i32(2), call.u32(3) & 0xffffff, false);
			call.ret(1);
		});
	});
	// GetPath(dc, points, types, count): the points of the finished path and what each does (PT_MOVETO 6, PT_LINETO 2, with
	// PT_CLOSEFIGURE 1 on the last of a closed figure); how many there are when the count is zero. The curves are already lines.
	registry.add("GetPath", 4, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (!dc.path || dc.path->open)
				throw uint32_t(1003);
			std::vector<int32_t> points;
			std::vector<uint8_t> types;
			for (const auto &figure : dc.path->figures) {
				const bool closed = figure.size() > 2 && figure.front() == figure.back();
				for (size_t i = 0; i < figure.size() - closed; ++i) {
					points.push_back(int32_t(std::lround(figure[i][0])));
					points.push_back(int32_t(std::lround(figure[i][1])));
					types.push_back(i ? 2 : 6);
				}
				if (closed)
					types.back() |= 1;
			}
			if (call.i32(3)) {
				if (call.i32(3) < 0 || size_t(call.i32(3)) < types.size())
					throw uint32_t(87);
				call.write(call[1], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(points.data()), points.size() * 4));
				call.write(call[2], types);
			}
			call.ret(types.size());
		}, uint64_t(-1));
	});
	registry.add("FlattenPath", 1, [=](ApiCall &call) {
		on_context(call, [&](DesktopDC &dc) {
			if (!dc.path || dc.path->open)
				throw uint32_t(1003);
			call.ret(1);
		});
	});
}

}
