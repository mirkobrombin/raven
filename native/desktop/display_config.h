#pragma once

#include "nt/api.h"
#include "region.h"

#include <functional>
#include <vector>

namespace raven {

// The display configuration calls: one adapter with a source for each monitor, which shows its part of the desktop. `screens`
// gives their rectangles, the primary one first; there is always one.
void register_display_config(ApiRegistry &registry, std::function<std::vector<DesktopRect>()> screens);

}
