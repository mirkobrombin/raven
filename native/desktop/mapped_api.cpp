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
