#include "windows.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

// Pointer, touch and gesture input. The mouse is the one pointer there is: a touch screen or a pen reaches windows as mouse input, so there
// are no touch or gesture messages, and no handles of theirs to look up.

namespace raven {

namespace {

using Names = std::initializer_list<std::pair<const char *, uint32_t>>;

constexpr uint32_t error_invalid_handle = 6, error_invalid_parameter = 87, error_not_implemented = 120, error_datatype_mismatch = 1629;
constexpr uint32_t mouse_pointer = 1, type_mouse_pointer = 4;

uint32_t message_time()
{
	return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct Point {
	double x = 0, y = 0;
};

Point nearest_on(Point from, Point to, Point point)
{
	const double dx = to.x - from.x, dy = to.y - from.y, length = dx * dx + dy * dy;
	const double along = length > 0 ? std::clamp(((point.x - from.x) * dx + (point.y - from.y) * dy) / length, 0.0, 1.0) : 0;
	return {from.x + along * dx, from.y + along * dy};
}

bool inside(const std::vector<Point> &shape, Point point)
{
	bool within = false;
	for (size_t at = 0, before = shape.size() - 1; at < shape.size(); before = at++) {
		const Point &a = shape[at], &b = shape[before];
		if ((a.y > point.y) != (b.y > point.y) && point.x < (b.x - a.x) * (point.y - a.y) / (b.y - a.y) + a.x)
			within = !within;
	}
	return within;
}

// How well a touch meets a control's shape: TOUCH_HIT_TESTING_PROXIMITY_EVALUATION has a score, 0 the best and 0xfff none at all, and the
// point of the shape nearest to the touch.
void evaluate(ApiCall &call, const std::vector<Point> &shape, uint64_t input, uint64_t output)
{
	const Point touch{double(call.load<int32_t>(input + 4)), double(call.load<int32_t>(input + 8))};
	Point best = touch;
	double distance = 0;
	if (!inside(shape, touch)) {
		distance = std::numeric_limits<double>::max();
		for (size_t at = 0; at < shape.size(); ++at) {
			const auto near = nearest_on(shape[at], shape[(at + 1) % shape.size()], touch);
			if (const double away = std::hypot(near.x - touch.x, near.y - touch.y); away < distance) {
				distance = away;
				best = near;
			}
		}
	}
	// The contact reaches as far as its bounding box.
	const double left = call.load<int32_t>(input + 12), top = call.load<int32_t>(input + 16), right = call.load<int32_t>(input + 20),
		bottom = call.load<int32_t>(input + 24);
	const bool met = !distance || (best.x >= left && best.x <= right && best.y >= top && best.y <= bottom);
	const double reach = std::max(1.0, std::hypot(right - left, bottom - top));
	call.store<uint16_t>(output, met ? uint16_t(std::min(distance / reach, 1.0) * 0xffe) : 0xfff);
	call.store<int32_t>(output + 4, int32_t(std::lround(best.x)));
	call.store<int32_t>(output + 8, int32_t(std::lround(best.y)));
	call.ret(1);
}

}
