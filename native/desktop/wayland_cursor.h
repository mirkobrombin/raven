#pragma once

#include "cursor_picture.h"

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

struct wl_buffer;
struct wl_compositor;
struct wl_display;
struct wl_shm;
struct wl_surface;
struct wp_viewport;
struct wp_viewporter;

namespace raven {

// The pointer of a Wayland seat while it shows a cursor of the program. An animated cursor moves on by a thread of its own, as it does on
// Windows also while the program is busy.
class WaylandCursor {
public:
	WaylandCursor(wl_display *display, wl_compositor *compositor, wl_shm *shm);
	~WaylandCursor();
	WaylandCursor(const WaylandCursor &) = delete;
	WaylandCursor &operator=(const WaylandCursor &) = delete;

	// Gives a pointer or a pen the surface that is its cursor, with the serial of its arrival and the hot spot.
	using Attach = std::function<void(uint32_t serial, wl_surface *surface, int32_t x, int32_t y)>;
	// Shows a cursor from the pointer's arrival with that serial on; throws std::runtime_error when its buffers cannot be made.
	void show(Attach attach, uint32_t serial, std::shared_ptr<const CursorPicture> picture);
#ifdef RAVEN_WAYLAND_VIEWPORTER
	// How many pixels of the cursors shown from now on are one of the compositor's units.
	void shrink(wp_viewporter *viewporter, double density);
#endif
	// Lets go of the pointer, which shows something else now or is gone.
	void release();

private:
	void make_buffers(const CursorPicture &picture);
	void drop_buffers();
	void present(size_t frame);
	void animate(std::unique_lock<std::mutex> &hold);

	wl_display *display;
	wl_compositor *compositor;
	wl_shm *shm;
	std::mutex mutex;
	std::condition_variable changed;
	wl_surface *surface = nullptr;
	wp_viewport *viewport = nullptr;
	double density = 1;
	Attach attach;
	uint32_t serial = 0;
	std::shared_ptr<const CursorPicture> picture;
	// One for each frame. Their pixels never change, so a frame shows again without waiting for its buffer's release.
	std::vector<wl_buffer *> buffers;
	// Counts the cursors shown and let go, so that the thread sees that the one it moves on is gone.
	uint64_t generation = 0;
	bool ending = false;
	std::thread animation;
};

}
