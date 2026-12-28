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
		static const wl_buffer_listener released{[](void *data, wl_buffer *) { static_cast<Image *>(data)->held = false; }};
		for (const auto &frame : frames) {
			const uint64_t size = frame.offset + uint64_t(frame.stride) * height;
			if (size > INT32_MAX)
				return false;
			auto *const pool = wl_shm_create_pool(shm, frame.file, int32_t(size));
			images.push_back(std::make_unique<Image>());
			images.back()->buffer = wl_shm_pool_create_buffer(pool, int32_t(frame.offset), int32_t(width), int32_t(height), int32_t(frame.stride),
				red_first ? WL_SHM_FORMAT_XBGR8888 : WL_SHM_FORMAT_XRGB8888);
			wl_shm_pool_destroy(pool);
			wl_buffer_add_listener(images.back()->buffer, &released, images.back().get());
		}
		return true;
	}

	void show(size_t image) override
	{
		images[image]->held = true;
		wl_surface_attach(surface, images[image]->buffer, 0, 0);
		wl_surface_damage(surface, 0, 0, INT32_MAX, INT32_MAX);
		wl_surface_commit(surface);
		wl_display_flush(display);
	}

	bool held(size_t image) const override { return images[image]->held; }

	void listen(std::chrono::milliseconds longest) override
	{
		if (!wl_display_prepare_read_queue(display, queue)) {
			pollfd socket{wl_display_get_fd(display), POLLIN, 0};
			if (::poll(&socket, 1, int(longest.count())) > 0)
				wl_display_read_events(display);
			else
				wl_display_cancel_read(display);
		}
		wl_display_dispatch_queue_pending(display, queue);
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
