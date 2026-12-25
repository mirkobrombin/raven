#include "windows.h"
#include "nt/text.h"

#include <algorithm>
#include <array>
#include <cstring>

// The sizes and colours the screen can have. A program that asks for one gets a screen of that size to lay its windows out on; the host's own
// screen keeps its mode, and shows a window that covers the program's screen enlarged to fill it.

namespace raven {

namespace {

constexpr uint32_t bits_field = 0x40000, width_field = 0x80000, height_field = 0x100000, flags_field = 0x200000, frequency_field = 0x400000;
constexpr uint32_t only_test = 2, known_flags = 0x7000011f | 0x80000000U;
constexpr int32_t bad_mode = -2, bad_flags = -4, bad_parameter = -5;
constexpr uint32_t frequency = 60;

// Where DEVMODEW and DEVMODEA keep their fields: the narrow one has its two names in 32 bytes each instead of 32 characters.
struct Layout {
	size_t version, size, fields, bits, width, height, display_flags, frequency, whole;
};
constexpr Layout wide_layout{66, 68, 72, 168, 172, 176, 180, 184, 188}, narrow_layout{34, 36, 40, 104, 108, 112, 116, 120, 124};

constexpr std::array<std::pair<int32_t, int32_t>, 24> usual{{{640, 480}, {720, 480}, {720, 576}, {800, 600}, {1024, 768}, {1152, 864}, {1280, 720}, {1280, 768},
	{1280, 800}, {1280, 960}, {1280, 1024}, {1360, 768}, {1366, 768}, {1400, 1050}, {1440, 900}, {1600, 900}, {1600, 1024}, {1600, 1200}, {1680, 1050},
	{1920, 1080}, {1920, 1200}, {2560, 1440}, {2560, 1600}, {3840, 2160}}};

}

std::pair<int32_t, int32_t> NativeWindows::own_screen() const
{
	if (presentation.screen_size)
		if (const auto size = presentation.screen_size())
			return *size;
	const auto &metrics = std::as_const(objects).nonclient_metrics();
	return screen_before.value_or(std::pair{metrics.screen_x, metrics.screen_y});
}

// The modes in the order Windows lists them, smaller ones first and each with its three depths. The screen's own size is always one of them.
std::vector<NativeWindows::ScreenMode> NativeWindows::screen_modes() const
{
	const auto [width, height] = own_screen();
	std::vector<std::pair<int32_t, int32_t>> sizes;
	for (const auto &size : usual)
		if (size.first <= width && size.second <= height)
			sizes.push_back(size);
	if (std::find(sizes.begin(), sizes.end(), std::pair{width, height}) == sizes.end())
		sizes.emplace_back(width, height);
	std::sort(sizes.begin(), sizes.end());
	std::vector<ScreenMode> modes;
	for (const auto &size : sizes)
		for (const int32_t bits : {8, 16, 32})
			modes.push_back({size.first, size.second, bits});
	return modes;
}

// EnumDisplaySettings: a mode by its number, the current one (-1), or the one the screen has by itself (-2).
void NativeWindows::tell_screen_mode(ApiCall &call, bool ansi)
{
	const int32_t number = call.i32(1);
	const std::u16string device = u"\\\\.\\DISPLAY1";
	const auto modes = number >= 0 ? screen_modes() : std::vector<ScreenMode>{};
	const bool known = !call[0] || (ansi ? call.narrow(call[0], 32) == to_utf8(device) : call.wide(call[0], 64) == device);
	if (!known || number < -2 || number >= int32_t(modes.size())) {
		call.fail(0);
		return;
	}
	const auto &metrics = std::as_const(objects).nonclient_metrics();
	const auto own = own_screen();
	const ScreenMode mode = number >= 0 ? modes[size_t(number)] : number == -2 ? ScreenMode{own.first, own.second, 32} :
		chosen_mode.value_or(ScreenMode{metrics.screen_x, metrics.screen_y, 32});
	// A caller that leaves dmSize short still gets the fields up to dmICMMethod, with dmSize set to their size.
	const Layout &at = ansi ? narrow_layout : wide_layout;
	const uint32_t size = std::max<uint32_t>(call.load<uint16_t>(call[2] + at.size), uint32_t(at.whole));
	std::vector<uint8_t> bytes(size, 0);
	const auto put = [&](size_t offset, uint32_t value, size_t width) { std::memcpy(bytes.data() + offset, &value, width); };
	for (size_t index = 0; index < device.size(); ++index)
		put(ansi ? index : index * 2, device[index], ansi ? 1 : 2);
	put(at.version, 0x0401, 2);
	put(at.size, size, 2);
	// Position and orientation, which stay at zero, and the fields of the mode.
	put(at.fields, 0x20 | 0x80 | bits_field | width_field | height_field | flags_field | frequency_field, 4);
	put(at.bits, uint32_t(mode.bits), 4);
	put(at.width, uint32_t(mode.width), 4);
	put(at.height, uint32_t(mode.height), 4);
	put(at.frequency, frequency, 4);
	call.write(call[2], bytes);
	call.ret(1);
}
