#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace raven {

// Seals bytes under a key made from the secret of the prefix and the caller's entropy, so they open again in later runs of the same prefix
// and nowhere else. Empty when the host cannot.
std::vector<uint8_t> seal_data(std::span<const uint8_t> plain, std::span<const uint8_t> entropy);
// The bytes seal_data sealed; none when they were changed or the entropy is another.
std::optional<std::vector<uint8_t>> open_data(std::span<const uint8_t> sealed, std::span<const uint8_t> entropy);

}
