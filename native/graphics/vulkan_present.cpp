#include "graphics/vulkan_present.h"
#include "graphics/vulkan_inprocess.h"

#include <array>

namespace raven {

std::span<const std::string_view> VulkanPresenter::doors()
{
	static constexpr std::array<std::string_view, RAVEN_VULKAN_DOORS> names = RAVEN_VULKAN_DOOR_NAMES;
	return names;
}

bool VulkanPresenter::dispatch(std::string_view name)
{
	// A window's client area as width | height << 32; all ones for a window that is not there.
	if (name == doors()[RAVEN_VULKAN_DOOR_EXTENT]) {
		const auto size = windows.size ? windows.size(process.api_arguments(1)[0]) : std::nullopt;
		process.return_api(size ? uint64_t(size->first) | uint64_t(size->second) << 32 : ~uint64_t(0));
		return true;
	}
	return false;
}

}
