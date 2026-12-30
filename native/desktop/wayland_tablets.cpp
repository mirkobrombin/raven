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
