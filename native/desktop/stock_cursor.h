#pragma once

#include "objects.h"

namespace raven {

// A picture of a system cursor, by its IDC_ identifier, for programs that copy, measure or draw one. The host's pointer shows its own
// shape for it (see DesktopIcon::system).
const DesktopIcon &stock_cursor(uint32_t identifier);

}
