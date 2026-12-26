#pragma once

#include "pixels.h"

#include <span>
#include <string>

namespace raven {

Pixels decode_png(std::span<const uint8_t> bytes);
// The bytes of a PNG file with the pixels; empty when they cannot be written.
std::string encode_png(const Pixels &pixels);

}
