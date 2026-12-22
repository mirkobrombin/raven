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
