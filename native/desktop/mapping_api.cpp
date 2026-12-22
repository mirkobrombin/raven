#include "api.h"
#include "gdi.h"
#include "mapping.h"
#include "nt/api.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace raven {

namespace {

constexpr std::array<float, 6> identity{1, 0, 0, 1, 0, 0};

Transform read_transform(const ApiCall &call, uint64_t address)
{
	std::array<float, 6> value{};
	std::memcpy(value.data(), call.read(address, 24).data(), 24);
	return {value[0], value[1], value[2], value[3], value[4], value[5]};
}

std::array<float, 6> narrowed(const Transform &transform)
{
	std::array<float, 6> value;
	for (size_t i = 0; i < value.size(); ++i)
		value[i] = float(transform[i]);
	return value;
}

void write_transform(const ApiCall &call, uint64_t address, const std::array<float, 6> &value)
{
	call.write(address, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(value.data()), 24));
}

DeviceSize size_of(const DesktopObjects &objects, const DesktopDC &dc)
{
	const auto caps = [&](int32_t index) { return std::max<int32_t>(1, int32_t(device_caps(objects, dc, index))); };
	return {caps(8), caps(10), caps(4), caps(6)};
}

}
