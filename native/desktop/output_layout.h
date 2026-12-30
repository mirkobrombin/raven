#pragma once

#include "region.h"

#include <cstdint>
#include <span>
#include <vector>

namespace raven {

// An output of the host: where it lies in the units of the desktop, which can be larger than its pixels, and its size in pixels.
struct ScaledOutput {
	DesktopRect units{};
	int32_t width = 0, height = 0;
	// How many of its pixels are one unit.
	double density = 1;
};

// Where the outputs lie on a desktop of pixels whose origin is the corner of the first one. Outputs that touch still do, whatever their
// scales are, and two that do not overlap in units do not overlap there.
std::vector<DesktopRect> lay_out(std::span<const ScaledOutput> outputs);

}
