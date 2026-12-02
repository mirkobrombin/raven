#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace raven {

// Windows Media Audio as xWMA carries it: version 2 (WAVE_FORMAT_WMAUDIO2) or Pro (WAVE_FORMAT_WMAUDIO3), packets of `block` bytes.
// `extra` is what follows the WAVEFORMATEX, the codec's own data; xWMA usually gives none, and then the codec is told the flags of the
// streams xWMA encoders make.
struct WmaFormat {
	uint32_t version = 0, rate = 0, channels = 0, bytes_per_second = 0, block = 0;
	std::vector<uint8_t> extra;
};

// Whether the host has a decoder for the format, which GStreamer provides when its libav plugin is installed.
bool wma_decodable(const WmaFormat &format);

// The packets decoded to interleaved 32-bit floats, at most `frames` of them; empty when they could not be decoded.
std::vector<float> wma_decode(const WmaFormat &format, std::span<const uint8_t> packets, uint64_t frames);

}
