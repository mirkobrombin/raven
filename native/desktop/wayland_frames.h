#pragma once

#include "presentation.h"

#include <memory>
#include <span>

namespace raven {

// The images as buffers of a Wayland surface, or null where the compositor does not take them as they are. The surface outlives them.
std::unique_ptr<SharedFrames> wayland_shared_frames(const HostSurface &surface, std::span<const SharedFrame> images, uint32_t width,
	uint32_t height, bool red_first);

}
