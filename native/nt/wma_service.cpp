#include "kernel_context.h"
#include "wma_decoder.h"

#include <cstring>
#include <optional>

namespace raven {

namespace {

// A WAVEFORMATEX of WAVE_FORMAT_WMAUDIO2 or WAVE_FORMAT_WMAUDIO3, with the codec data its cbSize counts after it.
std::optional<WmaFormat> read_wma_format(ApiCall &call, uint64_t address)
{
	const auto bytes = call.read(address, 18);
	uint16_t tag, channels, block, extra;
	WmaFormat format;
	std::memcpy(&tag, bytes.data(), 2);
	std::memcpy(&channels, bytes.data() + 2, 2);
	std::memcpy(&format.rate, bytes.data() + 4, 4);
	std::memcpy(&format.bytes_per_second, bytes.data() + 8, 4);
	std::memcpy(&block, bytes.data() + 12, 2);
	std::memcpy(&extra, bytes.data() + 16, 2);
	if ((tag != 0x161 && tag != 0x162) || !channels || channels > 8 || !block || !format.rate || extra > 64)
		return std::nullopt;
	format.version = tag == 0x161 ? 2 : 3;
	format.channels = channels;
	format.block = block;
	format.extra = call.read(address + 18, extra);
	return format;
}

}

// UINT RavenWmaDecode(const WAVEFORMATEX *format, const BYTE *packets, UINT bytes, float *out, UINT frames): the packets decoded into at
// most `frames` frames of interleaved floats at out, and how many were written; with no packets, 1 when the host can decode the format
// at all. Zero when it cannot.
void register_wma_service(ApiRegistry &registry)
{
	registry.add("RavenWmaDecode", 5, [](ApiCall &call) {
		const auto format = call[0] ? read_wma_format(call, call[0]) : std::nullopt;
		if (!format) {
			call.ret(0);
			return;
		}
		if (!call[1]) {
			call.ret(wma_decodable(*format));
			return;
		}
		const auto packets = call.read(call[1], call.u32(2));
		const auto decoded = wma_decode(*format, packets, call.u32(4));
		if (call[3] && !decoded.empty())
			call.write(call[3], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(decoded.data()), decoded.size() * sizeof(float)));
		call.ret(decoded.size() / format->channels);
	});
}

}
