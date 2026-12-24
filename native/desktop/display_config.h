#pragma once

#include "nt/api.h"

#include <functional>
#include <utility>

namespace raven {

// The display configuration calls: one adapter whose one source, the desktop, shows on one monitor. `screen` gives its size in pixels.
void register_display_config(ApiRegistry &registry, std::function<std::pair<uint32_t, uint32_t>()> screen);

}
