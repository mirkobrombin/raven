#pragma once

#include "presentation.h"
#include "wayland_cursor.h"

#include <functional>
#include <memory>

struct wl_registry;
struct wl_seat;
struct wl_surface;
struct wp_cursor_shape_manager_v1;
struct zwp_tablet_manager_v2;
struct zwp_tablet_pad_v2;
struct zwp_tablet_seat_v2;
struct zwp_tablet_tool_v2;
struct zwp_tablet_v2;

namespace raven {

// The graphics tablets of a Wayland seat and the pens used on them (tablet-v2). A compositor that a client asked for them moves no pointer
// for a pen over its windows any more, so everything a pen does is told from here.
class WaylandTablets {
public:
	struct Host {
		// The program's window that a surface shows, 0 for none, and how many of the compositor's units one of its pixels is.
		std::function<std::pair<uint64_t, double>(wl_surface *)> window_of;
		std::function<void(DesktopEvent)> report;
		// A pen came to a window or its tip came down, with the serial of that, which later requests quote.
		std::function<void(uint32_t serial, bool pressed)> acted;
	};
	explicit WaylandTablets(Host host);
	~WaylandTablets();
	WaylandTablets(const WaylandTablets &) = delete;
	WaylandTablets &operator=(const WaylandTablets &) = delete;

	void bind(wl_registry *registry, uint32_t name);
	void use_seat(wl_seat *seat);
	// See DesktopPresentation::tablets.
	const std::vector<std::string> &names() const { return tablet_names; }
	// The cursor of the pens near a window: a picture, a shape named by the cursor-shape protocol, or none for shape 0. `make` makes what
	// shows a picture, and `shapes` is null where the compositor has no shapes.
	void show_cursor(uint32_t shape, const std::shared_ptr<const CursorPicture> &picture, wp_cursor_shape_manager_v1 *shapes,
		const std::function<std::unique_ptr<WaylandCursor>()> &make);

private:
	struct Tool;
	struct ToolEvents;
	struct TabletEvents;
	void watch();
	void add_tablet(zwp_tablet_v2 *proxy);
	void add_tool(zwp_tablet_tool_v2 *proxy);
	void end_frame(Tool &tool);

	Host host;
	zwp_tablet_manager_v2 *manager = nullptr;
	zwp_tablet_seat_v2 *tablet_seat = nullptr;
	wl_seat *seat = nullptr;
	// By their numbers, from 1; those that are gone keep their place.
	std::vector<zwp_tablet_v2 *> tablets;
	std::vector<std::string> tablet_names;
	std::vector<std::unique_ptr<Tool>> tools;
	uint32_t tools_seen = 0;
	std::vector<zwp_tablet_pad_v2 *> pads;
};

}
