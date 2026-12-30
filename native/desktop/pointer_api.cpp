#include "windows.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

// Pointer, touch and gesture input. The pointers are the mouse and a pen (pen_input.cpp, pen_api.cpp): a touch screen reaches windows as
// mouse input, so there are no touch or gesture messages, and no handles of theirs to look up.

namespace raven {

namespace {

using Names = std::initializer_list<std::pair<const char *, uint32_t>>;

constexpr uint32_t error_invalid_handle = 6, error_invalid_parameter = 87, error_not_implemented = 120, error_datatype_mismatch = 1629;
constexpr uint32_t mouse_pointer = 1, type_pen_pointer = 3, type_mouse_pointer = 4;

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

// POINTER_INFO of the mouse as it is now.
void NativeWindows::write_pointer_info(ApiCall &call, uint64_t address)
{
	const auto down = [this](uint32_t vk) { return (vk_delivered[vk] & 0x80) != 0; };
	uint32_t flags = 0x2 | 0x2000;  // in range, the primary pointer
	const uint32_t buttons[] = {1, 2, 4, 5, 6};
	for (uint32_t index = 0; index < 5; ++index)
		if (down(buttons[index]))
			flags |= 0x4 | 0x10U << index;  // in contact, by this button
	const size_t width = call.pointer_width(), points = 16 + 2 * width;
	std::vector<uint8_t> bytes(width == 8 ? 96 : 88, 0);
	const auto put = [&bytes](size_t at, uint32_t value) { std::memcpy(bytes.data() + at, &value, 4); };
	put(0, type_mouse_pointer);
	put(4, mouse_pointer);
	put(8, message_time());
	put(12, flags);
	call.write(address, bytes);
	call.store_pointer(address + 16 + width, window_at(cursor_x, cursor_y));
	const auto at = [&](size_t offset, uint32_t value) { call.store<uint32_t>(address + points + offset, value); };
	const auto himetric = [this](int32_t pixels) { return uint32_t(int32_t(int64_t(pixels) * 2540 / objects.nonclient_metrics().dpi)); };
	for (const size_t raw : {0, 16}) {
		at(raw, uint32_t(cursor_x));
		at(raw + 4, uint32_t(cursor_y));
		at(raw + 8, himetric(cursor_x));
		at(raw + 12, himetric(cursor_y));
	}
	at(32, message_time());
	at(36, 1);
	at(44, (down(0x10) ? 4 : 0) | (down(0x11) ? 8 : 0));
}

void NativeWindows::register_pointer_api(ApiRegistry &registry)
{
	// What is known of a pointer: the mouse as it is now, or a pen as its messages told it.
	const auto known = [this](ApiCall &call, std::shared_ptr<PenTrail> &trail) {
		trail = pen_trail(call.u32(0));
		if ((trail || call.u32(0) == mouse_pointer) && call[1])
			return true;
		call.fail(error_invalid_parameter);
		return false;
	};
	registry.add("GetPointerType", 2, [known](ApiCall &call) {
		std::shared_ptr<PenTrail> trail;
		if (!known(call, trail))
			return;
		call.store<uint32_t>(call[1], trail ? type_pen_pointer : type_mouse_pointer);
		call.ret(1);
	});
	// A pen has a cursor for its tip and one for its other end.
	registry.add("GetPointerCursorId", 2, [known](ApiCall &call) {
		std::shared_ptr<PenTrail> trail;
		if (!known(call, trail))
			return;
		call.store<uint32_t>(call[1], !trail ? 0 : trail->back().state.eraser ? 2 : 1);
		call.ret(1);
	});
	registry.add("GetPointerInfo", 2, [this, known](ApiCall &call) {
		std::shared_ptr<PenTrail> trail;
		if (!known(call, trail))
			return;
		if (trail)
			write_pen_info(call, call[1], trail->back(), trail->size(), false);
		else
			write_pointer_info(call, call[1]);
		call.ret(1);
	});
	// The mouse makes frames of one pointer and keeps no earlier ones: its history is what it is now. A frame has one pen.
	for (const bool history : {true, false})
		registry.add(history ? "GetPointerInfoHistory" : "GetPointerFrameInfo", 3, [this, known, history](ApiCall &call) {
			std::shared_ptr<PenTrail> trail;
			if (!known(call, trail))
				return;
			const auto room = call.load<uint32_t>(call[1]);
			const size_t count = trail && history ? trail->size() : 1;
			if (trail)
				write_pen_history(call, call[2], *trail, std::min<size_t>(room, count), false);
			else if (call[2] && room)
				write_pointer_info(call, call[2]);
			call.store<uint32_t>(call[1], uint32_t(count));
			call.ret(1);
		});
	registry.add("GetPointerFrameInfoHistory", 4, [this, known](ApiCall &call) {
		std::shared_ptr<PenTrail> trail;
		if (!known(call, trail))
			return;
		const auto room = call.load<uint32_t>(call[2]) ? call.load<uint32_t>(call[1]) : 0;
		if (trail)
			write_pen_history(call, call[3], *trail, room, false);
		else if (call[3] && room)
			write_pointer_info(call, call[3]);
		call.store<uint32_t>(call[1], trail ? uint32_t(trail->size()) : 1);
		call.store<uint32_t>(call[2], 1);
		call.ret(1);
	});
	// INPUT_TRANSFORM, a matrix of four by four floats: the mouse's points are not transformed.
	registry.add("GetPointerInputTransform", 3, [this](ApiCall &call) {
		if ((call.u32(0) != mouse_pointer && !pen_trail(call.u32(0))) || !call[2]) {
			call.fail(error_invalid_parameter);
			return;
		}
		for (uint32_t matrix = 0; matrix < std::max(1U, call.u32(1)); ++matrix)
			for (uint32_t place = 0; place < 16; ++place)
				call.store<float>(call[2] + (matrix * 16 + place) * sizeof(float), place % 5 ? 0.0F : 1.0F);
		call.ret(1);
	});
	registry.add("SkipPointerFrameMessages", 1, [this](ApiCall &call) {
		if (call.u32(0) == mouse_pointer || pen_trail(call.u32(0)))
			call.ret(1);
		else
			call.fail(error_invalid_parameter);
	});
	// Neither the mouse nor a pen has touch data.
	for (const auto &[name, words] : Names{{"GetPointerTouchInfo", 2}, {"GetPointerTouchInfoHistory", 3}, {"GetPointerFrameTouchInfo", 3},
			{"GetPointerFrameTouchInfoHistory", 4}})
		registry.add(name, words, [this](ApiCall &call) {
			call.fail(call.u32(0) == mouse_pointer || pen_trail(call.u32(0)) ? error_datatype_mismatch : error_invalid_parameter);
		});
	register_pen_api(registry);
	register_tablet_api(registry);
	register_wintab_api(registry);
	for (const auto &[name, words] : Names{{"GetTouchInputInfo", 4}, {"CloseTouchInputHandle", 1}, {"GetGestureInfo", 2},
			{"GetGestureExtraArgs", 3}, {"CloseGestureInfoHandle", 1}})
		registry.add(name, words, [](ApiCall &call) { call.fail(error_invalid_handle); });
	// Touch and pen input of a program's own making has nowhere to go.
	for (const auto &[name, words] : Names{{"InitializeTouchInjection", 2}, {"InjectTouchInput", 2}, {"CreateSyntheticPointerDevice", 3},
			{"InjectSyntheticPointerInput", 3}})
		registry.add(name, words, [](ApiCall &call) { call.fail(error_not_implemented); });
	registry.add("DestroySyntheticPointerDevice", 1, [](ApiCall &) {});
	registry.add("EvaluateProximityToRect", 3, [](ApiCall &call) {
		const double left = call.load<int32_t>(call[0]), top = call.load<int32_t>(call[0] + 4), right = call.load<int32_t>(call[0] + 8),
			bottom = call.load<int32_t>(call[0] + 12);
		evaluate(call, {{left, top}, {right, top}, {right, bottom}, {left, bottom}}, call[1], call[2]);
	});
	registry.add("EvaluateProximityToPolygon", 4, [](ApiCall &call) {
		std::vector<Point> shape;
		for (uint32_t index = 0; index < std::min(call.u32(0), 4096u); ++index)
			shape.push_back({double(call.load<int32_t>(call[1] + index * 8)), double(call.load<int32_t>(call[1] + index * 8 + 4))});
		if (shape.size() < 3)
			call.fail(error_invalid_parameter);
		else
			evaluate(call, shape, call[2], call[3]);
	});
	// The calls that came before SendInput: mouse_event(flags, x, y, data, extra) and keybd_event(key, scan, flags, extra).
	registry.add("mouse_event", 5, [this](ApiCall &call) { type_mouse(call.i32(1), call.i32(2), call.u32(3), call.u32(0)); });
	registry.add("keybd_event", 4, [this](ApiCall &call) { type_key(call.u32(0) & 0xff, call.u32(1) & 0xff, call.u32(2) & 3); });
}

}
