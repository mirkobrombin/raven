#pragma once

// The filter a blit needs: one that keeps the size of what it copies takes each texel at its centre, where linear filtering gives the
// texel itself. Asked for the nearest one, a driver that can copy the image does, instead of drawing it; Direct3D 12 presents this way.
#include <stdint.h>
#include <stdlib.h>
#include <vulkan/vulkan_core.h>

static inline int raven_same_size(const VkOffset3D *source, const VkOffset3D *target)
{
	return abs(source[1].x - source[0].x) == abs(target[1].x - target[0].x) && abs(source[1].y - source[0].y) == abs(target[1].y - target[0].y) &&
		abs(source[1].z - source[0].z) == abs(target[1].z - target[0].z);
}

static inline VkFilter raven_blit_filter(VkFilter filter, uint32_t count, const VkImageBlit *regions)
{
	for (uint32_t index = 0; filter == VK_FILTER_LINEAR && index < count; ++index)
		if (!raven_same_size(regions[index].srcOffsets, regions[index].dstOffsets))
			return filter;
	return filter == VK_FILTER_LINEAR ? VK_FILTER_NEAREST : filter;
}

static inline VkFilter raven_blit_filter2(const VkBlitImageInfo2 *info)
{
	for (uint32_t index = 0; info->filter == VK_FILTER_LINEAR && index < info->regionCount; ++index)
		if (!raven_same_size(info->pRegions[index].srcOffsets, info->pRegions[index].dstOffsets))
			return info->filter;
	return info->filter == VK_FILTER_LINEAR ? VK_FILTER_NEAREST : info->filter;
}
