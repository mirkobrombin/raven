#pragma once

#include "graphics/vulkan_bridge.h"

#include <span>
#include <string_view>

namespace raven {

// What the runtime does for a program whose Vulkan calls run in its own process (graphics/vulkan_inprocess*.c) and that only the runtime
// can: answer for its windows. The guest's library calls the doors, private exports of vulkan-1.dll that stay traps, from Windows code.
class VulkanPresenter {
public:
	VulkanPresenter(NativeProcess &process, VulkanBridge::SurfaceSource windows) : process(process), windows(std::move(windows)) {}
	// The doors' names, in the order the library numbers them (graphics/vulkan_inprocess.h).
	static std::span<const std::string_view> doors();
	bool dispatch(std::string_view name);

private:
	NativeProcess &process;
	VulkanBridge::SurfaceSource windows;
};

}
