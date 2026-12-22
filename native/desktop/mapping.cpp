#include "mapping.h"
#include "gdi.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <numbers>

namespace raven {

Transform multiply(const Transform &a, const Transform &b)
{
	return {a[0] * b[0] + a[1] * b[2], a[0] * b[1] + a[1] * b[3], a[2] * b[0] + a[3] * b[2], a[2] * b[1] + a[3] * b[3],
		a[4] * b[0] + a[5] * b[2] + b[4], a[4] * b[1] + a[5] * b[3] + b[5]};
}

std::optional<Transform> inverse(const Transform &t)
{
	const double determinant = t[0] * t[3] - t[1] * t[2];
	if (determinant == 0 || !std::isfinite(determinant))
		return std::nullopt;
	return Transform{t[3] / determinant, -t[1] / determinant, -t[2] / determinant, t[0] / determinant,
		(t[2] * t[5] - t[3] * t[4]) / determinant, (t[1] * t[4] - t[0] * t[5]) / determinant};
}

std::array<double, 2> apply(const Transform &t, double x, double y)
{
	return {x * t[0] + y * t[2] + t[4], x * t[1] + y * t[3] + t[5]};
}

Transform page_transform(const DesktopDC &dc)
{
	const auto &map = dc.mapping;
	const double scale_x = double(map.viewport_width) / map.window_width, scale_y = double(map.viewport_height) / map.window_height;
	return {scale_x, 0, 0, scale_y, dc.viewport_org_x - dc.window_org_x * scale_x, dc.viewport_org_y - dc.window_org_y * scale_y};
}

Transform device_transform(const DesktopDC &dc)
{
	Transform world;
	for (size_t i = 0; i < world.size(); ++i)
		world[i] = dc.world[i];
	return multiply(world, page_transform(dc));
}

void move_path(DesktopDC &dc, int32_t dx, int32_t dy)
{
	if (dc.path)
		for (auto &figure : dc.path->figures)
			for (auto &point : figure) {
				point[0] += dc.user_dx - dx;
				point[1] += dc.user_dy - dy;
			}
}

void settle_mapping(DesktopDC &dc)
{
	const auto &map = dc.mapping;
	dc.mapped = map.window_width != map.viewport_width || map.window_height != map.viewport_height ||
		dc.world != std::array<float, 6>{1, 0, 0, 1, 0, 0};
	const int32_t dx = dc.mapped ? 0 : dc.viewport_org_x - dc.window_org_x, dy = dc.mapped ? 0 : dc.viewport_org_y - dc.window_org_y;
	move_path(dc, dx, dy);
	dc.origin_x += dx - dc.user_dx;
	dc.origin_y += dy - dc.user_dy;
	dc.user_dx = dx;
	dc.user_dy = dy;
}

namespace {

int32_t whole(double value)
{
	return int32_t(std::clamp(std::floor(value + 0.5), double(INT32_MIN), double(INT32_MAX)));
}

DesktopRect around(const std::array<std::array<double, 2>, 4> &corners)
{
	double left = corners[0][0], top = corners[0][1], right = left, bottom = top;
	for (const auto &[x, y] : corners) {
		left = std::min(left, x);
		right = std::max(right, x);
		top = std::min(top, y);
		bottom = std::max(bottom, y);
	}
	return {whole(left), whole(top), whole(right), whole(bottom)};
}

}

DeviceMap::DeviceMap(const DesktopDC &dc)
	: forward(dc.mapped ? device_transform(dc) : Transform{1, 0, 0, 1, 0, 0})
{
	upright = forward[1] == 0 && forward[2] == 0;
	scale_x = std::hypot(forward[0], forward[1]);
	scale_y = std::hypot(forward[2], forward[3]);
}

std::array<int32_t, 2> DeviceMap::point(double x, double y) const
{
	const auto at = exact(x, y);
	return {whole(at[0]), whole(at[1])};
}

std::array<int32_t, 2> DeviceMap::logical(double x, double y) const
{
	const auto back = inverse(forward);
	if (!back)
		return {0, 0};
	const auto at = apply(*back, x, y);
	return {whole(at[0]), whole(at[1])};
}

std::vector<std::array<double, 2>> DeviceMap::corners(const DesktopRect &r) const
{
	return {exact(r.left, r.top), exact(r.right, r.top), exact(r.right, r.bottom), exact(r.left, r.bottom)};
}

DesktopRect DeviceMap::box(const DesktopRect &r) const
{
	return around({exact(r.left, r.top), exact(r.right, r.top), exact(r.right, r.bottom), exact(r.left, r.bottom)});
}

DesktopRect DeviceMap::logical_box(const DesktopRect &r) const
{
	const auto back = inverse(forward);
	if (!back)
		return {0, 0, 0, 0};
	return around({apply(*back, r.left, r.top), apply(*back, r.right, r.top), apply(*back, r.right, r.bottom), apply(*back, r.left, r.bottom)});
}

DesktopRegion DeviceMap::region(const DesktopRegion &source) const
{
	DesktopRegion result;
	for (const auto &rect : source.rectangles()) {
		if (upright) {
			if (const auto mapped = box(rect); mapped.left < mapped.right && mapped.top < mapped.bottom)
				result.add(mapped);
		} else {
			for (const auto &run : polygon_region({corners(rect)}, true).rectangles())
				result.add(run);
		}
	}
	return result;
}

int32_t DeviceMap::width(int32_t value) const
{
	return whole(value * scale_x);
}

int32_t DeviceMap::height(int32_t value) const
{
	return whole(value * scale_y);
}

const DesktopFont *context_font(const DesktopObjects &objects, const DesktopDC &dc)
{
	const auto *font = objects.font(dc.font);
	if (!font || !dc.mapped)
		return font;
	thread_local DesktopFont mapped;
	mapped = *font;
	const DeviceMap map(dc);
	// LOGFONT: height, width, escapement and orientation, the angles in tenths of a degree counterclockwise.
	std::array<int32_t, 4> measures;
	std::memcpy(measures.data(), mapped.definition.data(), sizeof(measures));
	// A font never shrinks to height zero, which would ask for the default size.
	const auto scaled = [](int32_t value, double scale) {
		const auto size = whole(value * scale);
		return size || !value ? size : value < 0 ? -1 : 1;
	};
	measures[0] = scaled(measures[0], map.scale_y);
	measures[1] = scaled(measures[1], map.scale_x);
	// Only the world transform turns text; a mapping whose y axis points up leaves it upright.
	if (dc.world[1] != 0 || dc.world[2] != 0 || (dc.world[0] < 0 && dc.world[3] < 0)) {
		const auto turn = whole(std::atan2(-map.forward[1], map.forward[0]) * 1800 / std::numbers::pi);
		measures[2] = (measures[2] + turn + 3600) % 3600;
		measures[3] = (measures[3] + turn + 3600) % 3600;
	}
	std::memcpy(mapped.definition.data(), measures.data(), sizeof(measures));
	return &mapped;
}

bool set_map_mode(DesktopDC &dc, uint32_t mode, const DeviceSize &size)
{
	auto &map = dc.mapping;
	// The window is the device in the unit of the mode, given as units for each 25.4 mm, and y grows upwards.
	const auto metric = [&](double units) {
		map.window_width = int32_t(std::lround(size.millimetres_x * units / 25.4));
		map.window_height = int32_t(std::lround(size.millimetres_y * units / 25.4));
		map.viewport_width = size.pixels_x;
		map.viewport_height = -size.pixels_y;
	};
	switch (mode) {
	case 1: map.window_width = map.window_height = map.viewport_width = map.viewport_height = 1; break;
	case 2: case 7: metric(254); break;    // MM_LOMETRIC, and what MM_ISOTROPIC starts from
	case 3: metric(2540); break;           // MM_HIMETRIC
	case 4: metric(100); break;            // MM_LOENGLISH
	case 5: metric(1000); break;           // MM_HIENGLISH
	case 6: metric(1440); break;           // MM_TWIPS
	case 8: break;                         // MM_ANISOTROPIC keeps the extents there are
	default: return false;
	}
	map.mode = mode;
	settle_mapping(dc);
	return true;
}

void keep_isotropic(DesktopDC &dc, const DeviceSize &size)
{
	auto &map = dc.mapping;
	const double x = std::abs(double(map.viewport_width) * size.millimetres_x / (double(size.pixels_x) * map.window_width));
	const double y = std::abs(double(map.viewport_height) * size.millimetres_y / (double(size.pixels_y) * map.window_height));
	const auto shrink = [](int32_t &extent, double share) {
		const auto smaller = int32_t(std::floor(extent * share + 0.5));
		extent = smaller ? smaller : extent < 0 ? -1 : 1;
	};
	if (x > y)
		shrink(map.viewport_width, y / x);
	else if (y > x)
		shrink(map.viewport_height, x / y);
}

}
