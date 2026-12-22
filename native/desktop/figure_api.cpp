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

void NativeDesktop::register_figure_api(ApiRegistry &registry)
{
	// Runs a drawing handler on its context, translating thrown Windows errors into last-error and a zero return.
	const auto on_context = [this](ApiCall &call, const std::function<void(DesktopDC &)> &body) {
		try {
			auto *dc = objects.dc(call[0]);
			if (!dc)
				throw uint32_t(6);
			body(*dc);
		} catch (const uint32_t &error) {
			call.fail(error);
		} catch (const std::bad_alloc &) {
			call.fail(8);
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
		auto [left, right] = std::minmax({call.i32(1), call.i32(3)});
		auto [top, bottom] = std::minmax({call.i32(2), call.i32(4)});
		// The right and bottom edges are not part of the rectangle.
		const double rx = (double(right) - left - 1) / 2, ry = (double(bottom) - top - 1) / 2;
		if (rx <= 0 || ry <= 0)
			return Figure{};
		const double cx = left + rx, cy = top + ry;
		const auto angle = [&](int32_t x, int32_t y) { return std::atan2((cy - y) / ry, (x - cx) / rx); };
		const double start = angle(call.i32(5), call.i32(6)), turn = dc.arc_direction == 2 ? -1 : 1;
		double sweep = (angle(call.i32(7), call.i32(8)) - start) * turn;
		if (sweep <= 0)
			sweep += 2 * std::numbers::pi;
		return arc_figure(cx, cy, rx, ry, start, sweep * turn);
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
}

}
