#pragma once

#include <cstdint>

namespace raven {

// Guest processes share one interactive session.
inline constexpr uint32_t native_session_id = 1;

}
