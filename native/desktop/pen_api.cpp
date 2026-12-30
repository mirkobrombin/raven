#include "windows.h"
#include "nt/text.h"

#include <algorithm>
#include <cmath>
#include <cstring>

// What programs ask of a pen and of the graphics tablets.

namespace raven {

namespace {

constexpr uint32_t error_invalid_parameter = 87, error_datatype_mismatch = 1629, error_insufficient_buffer = 122;
constexpr uint32_t mouse_pointer = 1, type_pen_pointer = 3, device_external_pen = 2;
constexpr uint32_t full_pressure = 1024, device_pressure = 65535;
// A tablet's handle: its number after this.
constexpr uint64_t first_tablet = 0x00020000;

// Hundredths of a millimetre, which positions finer than a pixel are told in.
int32_t himetric(double pixels, uint32_t dpi)
{
	return int32_t(std::lround(pixels * 2540 / dpi));
}

// What a tablet reports, as its HID properties name them: a usage page and a usage with the range of the values.
struct Property {
	uint16_t page, usage;
	int32_t least, most;
	uint32_t unit;
};
constexpr uint32_t in_degrees = 0x14;
constexpr Property properties[] = {{1, 0x30, 0, 0, 0}, {1, 0x31, 0, 0, 0}, {0x0d, 0x30, 0, full_pressure, 0}, {0x0d, 0x3d, -90, 90, in_degrees},
	{0x0d, 0x3e, -90, 90, in_degrees}, {0x0d, 0x41, 0, 359, in_degrees}};

// POINTER_DEVICE_INFO: a tablet beside the screen, with a cursor for each end of its pen.
size_t device_size(ApiCall &call)
{
	return call.pointer_width() == 8 ? 1080 : 1064;
}

void write_device(ApiCall &call, uint64_t address, size_t number, const std::string &name)
{
	const size_t width = call.pointer_width();
	std::vector<uint8_t> bytes(device_size(call), 0);
	const auto put = [&bytes](size_t at, uint64_t value, size_t size) { std::memcpy(bytes.data() + at, &value, size); };
	put(width, first_tablet + number, width);
	put(2 * width, device_external_pen, 4);
	put(3 * width, 1, width);
	put(4 * width, 1, 4);
	put(4 * width + 4, 1, 2);
	const auto wide = from_utf8(name).substr(0, 519);
	std::memcpy(bytes.data() + 4 * width + 6, wide.data(), wide.size() * 2);
	call.write(address, bytes);
}

// A list whose length the second argument carries in and out: with no room given the call only tells how many there are.
template <typename Write> void write_list(ApiCall &call, uint32_t count, const Write &write)
{
	const auto room = call.load<uint32_t>(call[1]);
	call.store<uint32_t>(call[1], count);
	if (call[2] && room < count) {
		call.fail(error_insufficient_buffer);
		return;
	}
	for (uint32_t index = 0; call[2] && index < count; ++index)
		write(index);
	call.ret(1);
}

uint32_t pressure_of(const PenState &state)
{
	return uint32_t(uint64_t(std::min(state.pressure, device_pressure)) * full_pressure / device_pressure);
}

}

// What the messages of a pen told: those of the calling thread first, else the newest.
std::shared_ptr<NativeWindows::PenTrail> NativeWindows::pen_trail(uint32_t id) const
{
	const auto read = pen_read.find(environment.thread_id());
	if (read != pen_read.end() && read->second && read->second->back().id == id)
		return read->second;
	return pen_last && pen_last->back().id == id ? pen_last : nullptr;
}
