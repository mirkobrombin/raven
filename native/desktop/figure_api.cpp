#include "api.h"
#include "gdi.h"
#include "nt/api.h"

#include <cmath>
#include <cstring>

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
}

}
