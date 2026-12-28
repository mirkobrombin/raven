#include "wayland_frames.h"

#include <climits>
#include <poll.h>
#include <string_view>
#include <vector>
#include <wayland-client.h>

namespace raven {

namespace {

// Everything here is on an event queue of its own, as a graphics driver's objects are, so that any thread may show a frame while the
// desktop reads the same connection.
class WaylandFrames final : public SharedFrames {
public:
	explicit WaylandFrames(const HostSurface &host) : display(static_cast<wl_display *>(host.display)), surface(static_cast<wl_surface *>(host.surface))
	{
	}

	~WaylandFrames() override
	{
		for (const auto &image : images)
			if (image->buffer)
				wl_buffer_destroy(image->buffer);
		if (shm)
			wl_shm_destroy(shm);
		if (registry)
			wl_registry_destroy(registry);
		if (queue)
			wl_event_queue_destroy(queue);
		wl_display_flush(display);
	}

	bool open(std::span<const SharedFrame> frames, uint32_t width, uint32_t height, bool red_first)
	{
		queue = wl_display_create_queue(display);
		auto *const wrapped = queue ? static_cast<wl_display *>(wl_proxy_create_wrapper(display)) : nullptr;
		if (!wrapped)
			return false;
		wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapped), queue);
		registry = wl_display_get_registry(wrapped);
		wl_proxy_wrapper_destroy(wrapped);
		static const wl_registry_listener globals{[](void *data, wl_registry *from, uint32_t name, const char *interface, uint32_t) {
			auto &self = *static_cast<WaylandFrames *>(data);
			if (self.shm || std::string_view(interface) != wl_shm_interface.name)
				return;
			self.shm = static_cast<wl_shm *>(wl_registry_bind(from, name, &wl_shm_interface, 1));
			static const wl_shm_listener formats{[](void *owner, wl_shm *, uint32_t format) {
				static_cast<WaylandFrames *>(owner)->takes_red_first |= format == WL_SHM_FORMAT_XBGR8888;
			}};
			wl_shm_add_listener(self.shm, &formats, data);
		}, [](void *, wl_registry *, uint32_t) {}};
		if (!registry || wl_registry_add_listener(registry, &globals, this) || wl_display_roundtrip_queue(display, queue) < 0 || !shm ||
			wl_display_roundtrip_queue(display, queue) < 0 || (red_first && !takes_red_first))
			return false;
		return true;
	}

private:
	struct Image {
		wl_buffer *buffer = nullptr;
		// Attached, and not yet released by the compositor.
		bool held = false;
	};
	wl_display *display;
	wl_surface *surface;
	wl_event_queue *queue = nullptr;
	wl_registry *registry = nullptr;
	wl_shm *shm = nullptr;
	bool takes_red_first = false;
	std::vector<std::unique_ptr<Image>> images;
};

}

std::unique_ptr<SharedFrames> wayland_shared_frames(const HostSurface &surface, std::span<const SharedFrame> images, uint32_t width,
	uint32_t height, bool red_first)
{
	if (surface.platform != HostPlatform::wayland || !surface.display || !surface.surface)
		return nullptr;
	auto made = std::make_unique<WaylandFrames>(surface);
	return made->open(images, width, height, red_first) ? std::move(made) : nullptr;
}

}
