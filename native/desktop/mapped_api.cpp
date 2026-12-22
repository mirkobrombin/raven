#include "api.h"
#include "gdi.h"
#include "mapped_api.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>
#include <tuple>

// Drawing on a mapped context, one whose map mode or world transform scales or turns. The drawing handlers know pixels alone: here their
// coordinates are converted first, and what they measured is converted back. Shapes a turned context cannot give as a rectangle become
// polygons, and images are read back pixel by pixel.

namespace raven {

namespace {

std::vector<int32_t> rounded_points(const Figure &figure)
{
	std::vector<int32_t> points;
	for (const auto &point : figure) {
		points.push_back(int32_t(std::lround(point[0])));
		points.push_back(int32_t(std::lround(point[1])));
	}
	return points;
}

// The points of the guest in the coordinates the drawing handlers take.
std::vector<int32_t> converted_points(const ApiCall &call, uint64_t address, uint64_t count, const DeviceMap &map)
{
	if (count > 1048576)
		throw uint32_t(87);
	std::vector<int32_t> points(count * 2);
	const auto bytes = call.read(address, points.size() * 4);
	std::memcpy(points.data(), bytes.data(), bytes.size());
	for (size_t i = 0; i < points.size(); i += 2) {
		const auto at = map.point(points[i], points[i + 1]);
		points[i] = at[0];
		points[i + 1] = at[1];
	}
	return points;
}

}

void wrap_mapped(ApiRegistry &registry, DesktopObjects &objects, std::string_view name, MappedBody body)
{
	const auto known = registry.find(name);
	if (!known)
		return;
	registry.wrap(name, known->first, [&objects, body = std::move(body)](ApiCall &call, const ApiHandler &previous) {
		auto *dc = objects.dc(call[0]);
		if (!dc || !dc->mapped) {
			previous(call);
			return;
		}
		const DeviceMap map(*dc);
		// The handlers take the current position in pixels as well; the context keeps it in logical units.
		const std::array<int32_t, 2> logical{dc->position_x, dc->position_y}, device = map.point(logical[0], logical[1]);
		dc->position_x = device[0];
		dc->position_y = device[1];
		MappedDrawing drawing{call, *dc, map, previous};
		const auto settle = [&] {
			auto position = logical;
			if (dc->position_x != device[0] || dc->position_y != device[1])
				position = map.logical(dc->position_x, dc->position_y);
			if (call.result && drawing.position)
				position = *drawing.position;
			dc->position_x = position[0];
			dc->position_y = position[1];
		};
		try {
			body(drawing);
		} catch (const uint32_t &error) {
			call.fail(error);
		} catch (...) {
			settle();
			throw;
		}
		settle();
	});
}

void NativeDesktop::register_mapped_api(ApiRegistry &registry)
{
	const auto wrap = [this, &registry](std::string_view name, MappedBody body) { wrap_mapped(registry, objects, name, std::move(body)); };
	// The handlers other calls are answered through, as they were before any was wrapped.
	const auto plain = [&registry](std::string_view name) { return registry.find(name)->second; };
	const auto polygon = plain("Polygon"), polyline = plain("Polyline"), polyline_to = plain("PolylineTo");
	const auto draw_figure = [](MappedDrawing &drawing, const ApiHandler &through, const Figure &figure) {
		const auto points = rounded_points(figure);
		const auto address = lend_values(drawing.call, points);
		drawing.answer(through, {drawing.call[0], address, points.size() / 2});
	};

	// ---- lines and polygons ----
	wrap("LineTo", [](MappedDrawing &drawing) {
		const std::array<int32_t, 2> end{drawing.call.i32(1), drawing.call.i32(2)};
		const auto at = drawing.map.point(end[0], end[1]);
		drawing.position = end;
		drawing.answer(drawing.handler, {drawing.call[0], word(at[0]), word(at[1])});
	});
	for (const auto *name : {"Polygon", "Polyline", "PolylineTo", "PolyBezier", "PolyBezierTo"})
		wrap(name, [to = std::string_view(name).ends_with("To")](MappedDrawing &drawing) {
			auto &call = drawing.call;
			const auto count = call.u32(2);
			if (to && count && count <= 1048576) {
				const auto last = call[1] + uint64_t(count - 1) * 8;
				drawing.position = {{call.load<int32_t>(last), call.load<int32_t>(last + 4)}};
			}
			drawing.answer(drawing.handler, {call[0], lend_values(call, converted_points(call, call[1], count, drawing.map)), count});
		});
	for (const auto *name : {"PolyPolyline", "PolyPolygon"})
		wrap(name, [](MappedDrawing &drawing) {
			auto &call = drawing.call;
			if (call.u32(3) > 65536)
				throw uint32_t(87);
			uint64_t total = 0;
			for (uint32_t i = 0; i < call.u32(3); ++i)
				total += call.load<uint32_t>(call[2] + uint64_t(i) * 4);
			drawing.answer(drawing.handler, {call[0], lend_values(call, converted_points(call, call[1], total, drawing.map)), call[2], call[3]});
		});
	wrap("PolyDraw", [](MappedDrawing &drawing) {
		auto &call = drawing.call;
		drawing.answer(drawing.handler, {call[0], lend_values(call, converted_points(call, call[1], call.u32(3), drawing.map)), call[2], call[3]});
	});
	wrap("GetPath", [](MappedDrawing &drawing) {
		auto &call = drawing.call;
		drawing.handler(call);
		if (!call.i32(3) || int32_t(call.result) <= 0)
			return;
		for (uint64_t i = 0; i < call.result; ++i) {
			const auto at = call[1] + i * 8;
			const auto point = drawing.map.logical(call.load<int32_t>(at), call.load<int32_t>(at + 4));
			call.store<int32_t>(at, point[0]);
			call.store<int32_t>(at + 4, point[1]);
		}
	});

	// ---- shapes in a rectangle ----
	// A curve is worked out as large as it is drawn, so that it gets as many lines as it needs, and turned afterwards.
	const auto turned = [](const DeviceMap &map, Figure figure, double scale) {
		for (auto &point : figure)
			point = map.exact(point[0] / scale, point[1] / scale);
		return figure;
	};
	for (const auto *name : {"Rectangle", "Ellipse", "RoundRect"})
		wrap(name, [=, shape = std::string_view(name)](MappedDrawing &drawing) {
			auto &call = drawing.call;
			const DesktopRect rect{call.i32(1), call.i32(2), call.i32(3), call.i32(4)};
			if (drawing.map.upright) {
				const auto box = drawing.map.box(rect);
				auto words = drawing.words();
				words[1] = word(box.left);
				words[2] = word(box.top);
				words[3] = word(box.right);
				words[4] = word(box.bottom);
				if (shape == "RoundRect") {
					words[5] = word(drawing.map.width(std::abs(call.i32(5))));
					words[6] = word(drawing.map.height(std::abs(call.i32(6))));
				}
				drawing.answer(drawing.handler, std::move(words));
				return;
			}
			if (shape == "Rectangle") {
				draw_figure(drawing, polygon, drawing.map.corners(rect));
				return;
			}
			const double scale = std::max({drawing.map.scale_x, drawing.map.scale_y, 1.0});
			const auto grown = [&](int64_t value) { return int32_t(std::lround(std::clamp(double(value) * scale, -1e8, 1e8))); };
			const auto [left, right] = std::minmax({rect.left, rect.right});
			const auto [top, bottom] = std::minmax({rect.top, rect.bottom});
			const bool round = shape == "RoundRect";
			const auto figure = rounded_figure(grown(left), grown(top), grown(right), grown(bottom),
				grown(round ? std::abs(int64_t(call.i32(5))) : int64_t(right) - left), grown(round ? std::abs(int64_t(call.i32(6))) : int64_t(bottom) - top));
			draw_figure(drawing, polygon, turned(drawing.map, figure, scale));
		});
	for (const auto *name : {"Arc", "ArcTo", "Chord", "Pie"})
		wrap(name, [=, shape = std::string_view(name)](MappedDrawing &drawing) {
			auto &call = drawing.call;
