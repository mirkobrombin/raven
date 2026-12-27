#include "graphics/blit_filter.h"

#include <cstdio>

static VkImageBlit region(int32_t from, int32_t to, int32_t wide, int32_t high)
{
	VkImageBlit blit{};
	blit.srcOffsets[0] = {from, 0, 0};
	blit.srcOffsets[1] = {to, 90, 1};
	blit.dstOffsets[1] = {wide, high, 1};
	return blit;
}

int main()
{
	const VkImageBlit same = region(20, 180, 160, 90), mirrored = region(180, 20, 160, 90), wider = region(20, 180, 161, 90),
		higher = region(20, 180, 160, 45);
	const VkImageBlit mixed[] = {same, wider}, equal[] = {same, mirrored};
	VkImageBlit2 modern{};
	modern.dstOffsets[1] = modern.srcOffsets[1] = {64, 64, 1};
	VkBlitImageInfo2 info{};
	info.regionCount = 1;
	info.pRegions = &modern;
	info.filter = VK_FILTER_LINEAR;
	bool right = raven_blit_filter(VK_FILTER_LINEAR, 2, equal) == VK_FILTER_NEAREST && raven_blit_filter(VK_FILTER_LINEAR, 2, mixed) == VK_FILTER_LINEAR &&
		raven_blit_filter(VK_FILTER_LINEAR, 1, &higher) == VK_FILTER_LINEAR && raven_blit_filter(VK_FILTER_NEAREST, 1, &wider) == VK_FILTER_NEAREST &&
		raven_blit_filter(VK_FILTER_CUBIC_EXT, 1, &same) == VK_FILTER_CUBIC_EXT && raven_blit_filter2(&info) == VK_FILTER_NEAREST;
	modern.dstOffsets[1].y = 63;
	right = right && raven_blit_filter2(&info) == VK_FILTER_LINEAR;
	std::puts(right ? "blit filters agree" : "FAIL a blit's filter differs");
	return right ? 0 : 1;
}
