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
	// The right and bottom edges are part of the rectangle in GM_ADVANCED, and not in GM_COMPATIBLE, which is how the handlers take it.
	for (const auto *name : {"Rectangle", "Ellipse", "RoundRect", "Arc", "ArcTo", "Chord", "Pie"})
		registry.wrap(name, registry.find(name)->first, [this, words = registry.find(name)->first](ApiCall &call, const ApiHandler &previous) {
			const auto *dc = objects.dc(call[0]);
			if (!dc || dc->graphics_mode != 2) {
				previous(call);
				return;
			}
			std::vector<uint64_t> arguments;
			for (uint32_t i = 0; i < words; ++i)
				arguments.push_back(call[i]);
			for (const size_t low : {1, 2}) {
				const auto [from, to] = std::minmax({call.i32(low), call.i32(low + 2)});
				arguments[low] = word(from);
				arguments[low + 2] = word(int32_t(std::min<int64_t>(int64_t(to) + 1, INT32_MAX)));
			}
			auto inclusive = call.with(std::move(arguments));
			previous(inclusive);
			call.ret(inclusive.result);
		});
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
			auto &dc = drawing.dc;
			if (drawing.map.upright) {
				const auto box = drawing.map.box({call.i32(1), call.i32(2), call.i32(3), call.i32(4)});
				const auto start = drawing.map.point(call.i32(5), call.i32(6)), end = drawing.map.point(call.i32(7), call.i32(8));
				// The arc direction is one of the device in GM_COMPATIBLE and one of the logical plane, which can be mirrored, in GM_ADVANCED.
				const auto direction = dc.arc_direction;
				if (dc.graphics_mode == 2 && drawing.map.forward[0] * drawing.map.forward[3] < 0)
					dc.arc_direction = 3 - direction;
				drawing.answer(drawing.handler, {call[0], word(box.left), word(box.top), word(box.right), word(box.bottom), word(start[0]), word(start[1]),
					word(end[0]), word(end[1])});
				dc.arc_direction = direction;
				return;
			}
			const double scale = std::max({drawing.map.scale_x, drawing.map.scale_y, 1.0});
			const auto [left, right] = std::minmax({call.i32(1), call.i32(3)});
			const auto [top, bottom] = std::minmax({call.i32(2), call.i32(4)});
			auto figure = elliptical_figure(left * scale, top * scale, right * scale, bottom * scale, {call.i32(5) * scale, call.i32(6) * scale},
				{call.i32(7) * scale, call.i32(8) * scale}, dc.arc_direction == 2);
			if (figure.empty()) {
				call.ret(1);
				return;
			}
			if (shape == "Pie")
				figure.push_back({(double(left) + right) / 2 * scale, (double(top) + bottom) / 2 * scale});
			draw_figure(drawing, shape == "Arc" ? polyline : shape == "ArcTo" ? polyline_to : polygon, turned(drawing.map, figure, scale));
		});
	wrap("AngleArc", [=](MappedDrawing &drawing) {
		auto &call = drawing.call;
		const double start = std::bit_cast<float>(call.u32(4)), sweep = std::bit_cast<float>(call.u32(5));
		if (call.i32(3) < 0 || !std::isfinite(start) || !std::isfinite(sweep))
			throw uint32_t(87);
		const double scale = std::max({drawing.map.scale_x, drawing.map.scale_y, 1.0}), radius = call.i32(3) * scale, radian = std::numbers::pi / 180;
		draw_figure(drawing, polyline_to, turned(drawing.map, arc_figure(call.i32(1) * scale, call.i32(2) * scale, radius, radius, start * radian,
			sweep * radian), scale));
	});

	// ---- areas ----
	for (const auto *name : {"FillRect", "FrameRect"})
		wrap(name, [this, frame = std::string_view(name) == "FrameRect"](MappedDrawing &drawing) {
			auto &call = drawing.call;
			const auto rect = read_rectangle(call, call[1]);
			if (drawing.map.upright) {
				drawing.answer(drawing.handler, {call[0], lend_rectangle(call, drawing.map.box(rect)), call[2]});
				return;
			}
			const auto handle = !frame && call[2] && call[2] <= 31 ? objects.system_brush(int32_t(call[2] - 1)) : call[2];
			const auto *brush = objects.brush(handle);
			if (!brush)
				throw uint32_t(6);
			auto area = polygon_region({drawing.map.corners(rect)}, true);
			if (frame) {
				// The frame is one logical unit wide.
				const DesktopRect inner{rect.left + 1, rect.top + 1, rect.right - 1, rect.bottom - 1};
				if (inner.left < inner.right && inner.top < inner.bottom)
					area.combine(area, polygon_region({drawing.map.corners(inner)}, true), 4);
			}
			Painter painter(objects, drawing.dc);
			for (const auto &box : area.rectangles())
				painter.fill(box.left, box.top, box.right, box.bottom, *brush);
			if (painter.changed() && drawing.dc.leased)
				drew(drawing.dc);
			call.ret(1);
		});
	for (const auto *name : {"FillRgn", "FrameRgn"})
		wrap(name, [this, frame = std::string_view(name) == "FrameRgn"](MappedDrawing &drawing) {
			auto &call = drawing.call;
			const auto *region = objects.region(call[1]);
			if (!region)
				throw uint32_t(6);
			const auto converted = objects.add(drawing.map.region(*region));
			if (!converted)
				throw uint32_t(8);
			auto words = drawing.words();
			words[1] = converted;
			if (frame) {
				words[3] = word(std::max(1, drawing.map.width(call.i32(3))));
				words[4] = word(std::max(1, drawing.map.height(call.i32(4))));
			}
			drawing.answer(drawing.handler, std::move(words));
			objects.erase(converted);
		});
	wrap("RectVisible", [](MappedDrawing &drawing) {
		auto &call = drawing.call;
		drawing.answer(drawing.handler, {call[0], lend_rectangle(call, drawing.map.box(read_rectangle(call, call[1])))});
	});
	for (const auto *name : {"GetPixel", "FloodFill", "ExtFloodFill"})
		wrap(name, [](MappedDrawing &drawing) {
			const auto at = drawing.map.point(drawing.call.i32(1), drawing.call.i32(2));
			auto words = drawing.words();
			words[1] = word(at[0]);
			words[2] = word(at[1]);
			drawing.answer(drawing.handler, std::move(words));
		});
	wrap("OffsetClipRgn", [](MappedDrawing &drawing) {
		auto &call = drawing.call;
		const auto &forward = drawing.map.forward;
		const double x = call.i32(1), y = call.i32(2);
		drawing.answer(drawing.handler, {call[0], word(int32_t(std::lround(x * forward[0] + y * forward[2]))),
			word(int32_t(std::lround(x * forward[1] + y * forward[3])))});
	});
	wrap("GradientFill", [](MappedDrawing &drawing) {
		auto &call = drawing.call;
		const uint32_t count = call.u32(2), meshes = call.u32(4), mode = call.u32(5);
		if (mode > 2 || count > 65536 || meshes > 65536 || !call[1] || !call[3])
			throw uint32_t(87);
		// TRIVERTEX: x and y, then four 16-bit channels.
		auto vertices = call.read(call[1], size_t(count) * 16);
		const auto place = [&](size_t vertex, const std::array<int32_t, 2> &at) { std::memcpy(vertices.data() + vertex * 16, at.data(), 8); };
		const auto position = [&](size_t vertex) {
			std::array<int32_t, 2> at;
			std::memcpy(at.data(), vertices.data() + vertex * 16, 8);
			return at;
		};
		if (mode == 2 || drawing.map.upright) {
			for (size_t i = 0; i < count; ++i) {
				const auto at = position(i);
				place(i, drawing.map.point(at[0], at[1]));
			}
			drawing.answer(drawing.handler, {call[0], call.lend(std::move(vertices)), count, call[3], meshes, mode});
			return;
		}
		// A turned rectangle is two triangles, whose colours run along the same axis.
		std::vector<uint8_t> corners;
		std::vector<uint32_t> triangles;
		for (uint32_t i = 0; i < meshes; ++i) {
			const uint32_t first = call.load<uint32_t>(call[3] + uint64_t(i) * 8), second = call.load<uint32_t>(call[3] + uint64_t(i) * 8 + 4);
			if (first >= count || second >= count)
				throw uint32_t(87);
			const auto a = position(first), b = position(second);
			const auto [left, right] = std::minmax({a[0], b[0]});
			const auto [top, bottom] = std::minmax({a[1], b[1]});
			const auto base = uint32_t(corners.size() / 16);
			for (const auto &[x, y, later] : {std::tuple{left, top, false}, std::tuple{right, top, mode == 0}, std::tuple{right, bottom, true},
					std::tuple{left, bottom, mode == 1}}) {
				const auto at = drawing.map.point(x, y);
				const auto *bytes = reinterpret_cast<const uint8_t *>(at.data());
				corners.insert(corners.end(), bytes, bytes + 8);
				const auto *color = vertices.data() + size_t(later ? second : first) * 16 + 8;
				corners.insert(corners.end(), color, color + 8);
			}
			for (const uint32_t corner : {0, 1, 2, 0, 2, 3})
				triangles.push_back(base + corner);
		}
		const auto total = corners.size() / 16;
		const auto points = call.lend(std::move(corners)), mesh = lend_values(call, triangles);
		drawing.answer(drawing.handler, {call[0], points, total, mesh, triangles.size() / 3, 2});
	});
	register_mapped_images(registry);
	register_mapped_text(registry);
}

}
