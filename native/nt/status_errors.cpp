// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#include "status_errors.h"

#include <algorithm>
#include <iterator>

namespace raven {

namespace {

struct Run {
	uint32_t first, last, error;
	bool rising;
};

constexpr Run runs[] = {
#include "status_errors.inc"
};

}

uint32_t error_of_status(uint32_t status)
{
	// Statuses made from an error keep it in their lower half.
	const uint32_t facility = status >> 16;
	if (facility == 0x8007 || facility == 0xc007 || facility == 0xc001)
		return status & 0xffff;
	const auto after = std::upper_bound(std::begin(runs), std::end(runs), status, [](uint32_t value, const Run &run) { return value < run.first; });
	if (after == std::begin(runs))
		return 317;
	const Run &run = *std::prev(after);
	if (status > run.last)
		return 317;
	return run.rising ? run.error + (status - run.first) : run.error;
}

}
