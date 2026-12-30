#include "wayland_cursor.h"

#ifdef RAVEN_WAYLAND_VIEWPORTER
#include "viewporter-client-protocol.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <wayland-client.h>

namespace raven {

WaylandCursor::WaylandCursor(wl_display *display, wl_compositor *compositor, wl_shm *shm)
	: display(display), compositor(compositor), shm(shm) {}

WaylandCursor::~WaylandCursor()
{
	{
		const std::lock_guard hold(mutex);
		ending = true;
	}
	changed.notify_all();
	if (animation.joinable())
		animation.join();
#ifdef RAVEN_WAYLAND_VIEWPORTER
	if (viewport)
		wp_viewport_destroy(viewport);
#endif
	if (surface)
		wl_surface_destroy(surface);
	drop_buffers();
}

void WaylandCursor::drop_buffers()
{
	for (auto *buffer : buffers)
		wl_buffer_destroy(buffer);
	buffers.clear();
}

void WaylandCursor::make_buffers(const CursorPicture &shown)
{
	size_t size = 0;
	for (const auto &frame : shown.frames)
		size += frame.pixels.size();
	const int descriptor = int(syscall(SYS_memfd_create, "raven-cursor", MFD_CLOEXEC));
	if (descriptor < 0)
		throw std::runtime_error("Wayland cursor descriptor failed");
	auto *const pixels = ftruncate(descriptor, off_t(size)) < 0 ? MAP_FAILED : mmap(nullptr, size, PROT_WRITE, MAP_SHARED, descriptor, 0);
	if (pixels == MAP_FAILED) {
		close(descriptor);
		throw std::runtime_error("Wayland cursor mapping failed");
	}
	auto *const pool = wl_shm_create_pool(shm, descriptor, int32_t(size));
	close(descriptor);
	size_t at = 0;
	for (const auto &frame : shown.frames) {
		std::memcpy(static_cast<uint8_t *>(pixels) + at, frame.pixels.data(), frame.pixels.size());
		buffers.push_back(wl_shm_pool_create_buffer(pool, int32_t(at), int32_t(frame.width), int32_t(frame.height), int32_t(frame.width * 4),
			WL_SHM_FORMAT_ARGB8888));
		at += frame.pixels.size();
	}
	wl_shm_pool_destroy(pool);
	munmap(pixels, size);
}

void WaylandCursor::present(size_t index)
{
	const auto &frame = picture->frames[index];
	// Asking again moves the hot spot, which can differ between the frames.
	const auto units = [this](uint32_t pixels) { return density == 1 ? int32_t(pixels) : int32_t(std::lround(pixels / density)); };
	wl_pointer_set_cursor(pointer, serial, surface, units(frame.hotspot_x), units(frame.hotspot_y));
#ifdef RAVEN_WAYLAND_VIEWPORTER
	if (viewport)
		wp_viewport_set_destination(viewport, std::max(units(frame.width), 1), std::max(units(frame.height), 1));
#endif
	wl_surface_attach(surface, buffers[index], 0, 0);
	wl_surface_damage(surface, 0, 0, INT32_MAX, INT32_MAX);
	wl_surface_commit(surface);
	wl_display_flush(display);
}

#ifdef RAVEN_WAYLAND_VIEWPORTER
void WaylandCursor::shrink(wp_viewporter *viewporter, double wanted)
{
	const std::lock_guard hold(mutex);
	density = viewporter ? wanted : 1;
	if (density == 1 || viewport)
		return;
	if (!surface)
		surface = wl_compositor_create_surface(compositor);
	viewport = wp_viewporter_get_viewport(viewporter, surface);
}
#endif

void WaylandCursor::show(wl_pointer *shown_on, uint32_t arrival, std::shared_ptr<const CursorPicture> shown)
{
	const std::lock_guard hold(mutex);
	if (!surface)
		surface = wl_compositor_create_surface(compositor);
	if (picture != shown) {
		drop_buffers();
		picture.reset();
		make_buffers(*shown);
		picture = std::move(shown);
	}
	pointer = shown_on;
	serial = arrival;
	++generation;
	present(0);
	if (picture->frames.size() > 1 && !animation.joinable())
		animation = std::thread([this] {
			std::unique_lock own(mutex);
			animate(own);
		});
	changed.notify_all();
}

void WaylandCursor::release()
{
	const std::lock_guard hold(mutex);
	if (!pointer)
		return;
	pointer = nullptr;
	++generation;
	changed.notify_all();
}

void WaylandCursor::animate(std::unique_lock<std::mutex> &hold)
{
	while (!ending) {
		const auto moving = generation;
		const auto gone = [&] { return ending || generation != moving; };
		if (!pointer || picture->frames.size() < 2) {
			changed.wait(hold, gone);
			continue;
		}
		auto due = std::chrono::steady_clock::now();
		for (size_t frame = 0; !gone(); present(frame)) {
			due += std::chrono::milliseconds(picture->frames[frame].milliseconds);
			if (changed.wait_until(hold, due, gone))
				break;
			frame = (frame + 1) % picture->frames.size();
		}
	}
}

}
