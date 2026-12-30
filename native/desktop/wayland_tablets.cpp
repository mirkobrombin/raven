#include "wayland_tablets.h"

#ifdef RAVEN_WAYLAND_CURSOR_SHAPE
#include "cursor-shape-v1-client-protocol.h"
#endif
#include "tablet-v2-client-protocol.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <wayland-client.h>

namespace raven {

namespace {

// The buttons on a pen, by their Linux input codes.
constexpr uint32_t lower_button = 0x14b, upper_button = 0x14c;

double units(wl_fixed_t value)
{
	return wl_fixed_to_double(value);
}

}

struct WaylandTablets::Tool {
	WaylandTablets *owner = nullptr;
	zwp_tablet_tool_v2 *proxy = nullptr;
	wp_cursor_shape_device_v1 *shape_device = nullptr;
	std::unique_ptr<WaylandCursor> cursor;
	// How the pen is, as told since the last frame; the serial it came near with; the window it is over; and whether the program knows
	// that it is near.
	PenState state;
	uint32_t arrival = 0;
	uint64_t window = 0;
	double zoom = 1;
	bool reported = false;

	~Tool()
	{
		cursor.reset();
#ifdef RAVEN_WAYLAND_CURSOR_SHAPE
		if (shape_device)
			wp_cursor_shape_device_v1_destroy(shape_device);
#endif
		zwp_tablet_tool_v2_destroy(proxy);
	}
};

struct WaylandTablets::ToolEvents {
	static Tool &tool(void *data) { return *static_cast<Tool *>(data); }

	static const zwp_tablet_tool_v2_listener &of_tool()
	{
		static const auto listener = [] {
			zwp_tablet_tool_v2_listener value{};
			value.type = [](void *data, zwp_tablet_tool_v2 *, uint32_t type) { tool(data).state.eraser = type == ZWP_TABLET_TOOL_V2_TYPE_ERASER; };
			value.hardware_serial = [](void *, zwp_tablet_tool_v2 *, uint32_t, uint32_t) {};
			value.hardware_id_wacom = [](void *, zwp_tablet_tool_v2 *, uint32_t, uint32_t) {};
			value.capability = [](void *data, zwp_tablet_tool_v2 *, uint32_t capability) {
				tool(data).state.measures |= capability == ZWP_TABLET_TOOL_V2_CAPABILITY_PRESSURE ? PenState::has_pressure :
					capability == ZWP_TABLET_TOOL_V2_CAPABILITY_ROTATION ? PenState::has_rotation :
					capability == ZWP_TABLET_TOOL_V2_CAPABILITY_TILT ? PenState::has_tilt : 0;
			};
			value.done = [](void *, zwp_tablet_tool_v2 *) {};
			value.removed = [](void *data, zwp_tablet_tool_v2 *) {
				auto &gone = tool(data);
				auto &owner = *gone.owner;
				gone.state.in_range = false;
				owner.end_frame(gone);
				std::erase_if(owner.tools, [&](const auto &item) { return item.get() == &gone; });
			};
			value.proximity_in = [](void *data, zwp_tablet_tool_v2 *, uint32_t serial, zwp_tablet_v2 *tablet, wl_surface *surface) {
				auto &arrived = tool(data);
				auto &owner = *arrived.owner;
				std::tie(arrived.window, arrived.zoom) = owner.host.window_of(surface);
				const auto found = std::find(owner.tablets.begin(), owner.tablets.end(), tablet);
				arrived.state.tablet = found == owner.tablets.end() ? 0 : uint32_t(found - owner.tablets.begin()) + 1;
				arrived.state.in_range = arrived.window != 0;
				arrived.arrival = serial;
				owner.host.acted(serial, false);
			};
			value.proximity_out = [](void *data, zwp_tablet_tool_v2 *) {
				auto &state = tool(data).state;
				state.in_range = state.contact = false;
				state.buttons = 0;
				state.pressure = 0;
				tool(data).arrival = 0;
			};
			value.down = [](void *data, zwp_tablet_tool_v2 *, uint32_t serial) {
				tool(data).state.contact = true;
				tool(data).owner->host.acted(serial, true);
			};
			value.up = [](void *data, zwp_tablet_tool_v2 *) { tool(data).state.contact = false; };
			value.motion = [](void *data, zwp_tablet_tool_v2 *, wl_fixed_t x, wl_fixed_t y) {
				tool(data).state.x = units(x) / tool(data).zoom;
				tool(data).state.y = units(y) / tool(data).zoom;
			};
			value.pressure = [](void *data, zwp_tablet_tool_v2 *, uint32_t pressure) { tool(data).state.pressure = pressure; };
			value.distance = [](void *, zwp_tablet_tool_v2 *, uint32_t) {};
			value.tilt = [](void *data, zwp_tablet_tool_v2 *, wl_fixed_t x, wl_fixed_t y) {
				tool(data).state.tilt_x = std::clamp(int32_t(std::lround(units(x))), -90, 90);
				tool(data).state.tilt_y = std::clamp(int32_t(std::lround(units(y))), -90, 90);
			};
			value.rotation = [](void *data, zwp_tablet_tool_v2 *, wl_fixed_t degrees) {
				tool(data).state.rotation = uint32_t((std::lround(units(degrees)) % 360 + 360) % 360);
			};
			value.slider = [](void *, zwp_tablet_tool_v2 *, int32_t) {};
			value.wheel = [](void *, zwp_tablet_tool_v2 *, wl_fixed_t, int32_t) {};
			value.button = [](void *data, zwp_tablet_tool_v2 *, uint32_t, uint32_t button, uint32_t pressed) {
				const uint32_t bit = button == lower_button ? 1 : button == upper_button ? 2 : 0;
				auto &buttons = tool(data).state.buttons;
				buttons = pressed ? buttons | bit : buttons & ~bit;
			};
			value.frame = [](void *data, zwp_tablet_tool_v2 *, uint32_t) { tool(data).owner->end_frame(tool(data)); };
			return value;
		}();
		return listener;
	}
};
