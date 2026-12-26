#include "guest_core.h"

namespace raven::translate {

std::span<const uint8_t> guest_core()
{
	alignas(16) static constexpr uint8_t image[] = {
#include "guest_core.inc"
	};
	return image;
}

}
