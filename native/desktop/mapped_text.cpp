#include "api.h"
#include "gdi.h"
#include "mapped_api.h"

#include <algorithm>
#include <cmath>
#include <cstring>

// Text on mapped contexts. The font is already scaled and turned (see context_font), so the handlers measure and draw in pixels: the places
// they are given are converted to pixels, and what they measured back to logical units.

namespace raven {

namespace {

// Converts what a handler measured in pixels back to logical units, where the guest gets it.
void shrink(const ApiCall &call, uint64_t address, double scale)
{
	if (address && scale > 0)
		call.store<int32_t>(address, int32_t(std::lround(call.load<int32_t>(address) / scale)));
}

// The advances of a run in pixels. Each character starts where its logical position falls, so that the run is as long as it should be.
std::vector<int32_t> scaled_advances(const ApiCall &call, uint64_t address, int32_t count, size_t stride, double scale)
{
	std::vector<int32_t> advances;
	int64_t logical = 0, device = 0;
	for (int32_t i = 0; i < count; ++i) {
		logical += call.load<int32_t>(address + uint64_t(i) * stride);
		const auto next = std::llround(double(logical) * scale);
		advances.push_back(int32_t(next - device));
		device = next;
	}
	return advances;
}

}
