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
	const auto display = call[0] ? display_number(call, call[0], ansi) : 0;
	const auto &metrics = std::as_const(objects).nonclient_metrics();
	const auto area = metrics.monitor(display.value_or(0)).area;
	// A monitor beside the primary one has the host's mode alone.
	const ScreenMode beside{area.right - area.left, area.bottom - area.top, 32};
	const auto modes = number < 0 ? std::vector<ScreenMode>{} : display && *display ? std::vector{beside} : screen_modes();
	const std::string device = display_name(display.value_or(0));
	if (!display || number < -2 || number >= int32_t(modes.size())) {
		call.fail(0);
		return;
	}
	const auto own = own_screen();
	const ScreenMode mode = number >= 0 ? modes[size_t(number)] : *display ? beside : number == -2 ? ScreenMode{own.first, own.second, 32} :
		chosen_mode.value_or(ScreenMode{metrics.screen_x, metrics.screen_y, 32});
	// A caller that leaves dmSize short still gets the fields up to dmICMMethod, with dmSize set to their size.
	const Layout &at = ansi ? narrow_layout : wide_layout;
	const uint32_t size = std::max<uint32_t>(call.load<uint16_t>(call[2] + at.size), uint32_t(at.whole));
	std::vector<uint8_t> bytes(size, 0);
	const auto put = [&](size_t offset, uint32_t value, size_t width) { std::memcpy(bytes.data() + offset, &value, width); };
	for (size_t index = 0; index < device.size(); ++index)
		put(ansi ? index : index * 2, uint8_t(device[index]), ansi ? 1 : 2);
	put(at.version, 0x0401, 2);
	put(at.size, size, 2);
	// The monitor's place, the orientation, which stays at zero, and the fields of the mode.
	put(at.fields + 4, uint32_t(area.left), 4);
	put(at.fields + 8, uint32_t(area.top), 4);
	put(at.fields, 0x20 | 0x80 | bits_field | width_field | height_field | flags_field | frequency_field, 4);
	put(at.bits, uint32_t(mode.bits), 4);
	put(at.width, uint32_t(mode.width), 4);
	put(at.height, uint32_t(mode.height), 4);
	put(at.frequency, frequency, 4);
	call.write(call[2], bytes);
	call.ret(1);
}

// ChangeDisplaySettings: a mode of the list, or the screen's own one for no mode at all. What the caller leaves out stays as it is.
int32_t NativeWindows::change_screen_mode(ApiCall &call, uint64_t name, uint64_t wanted, uint32_t flags, bool ansi)
{
	const auto display = name ? display_number(call, name, ansi) : 0;
	if (!display)
		return bad_parameter;
	if (flags & ~known_flags)
		return bad_flags;
	// The mode of a monitor beside the primary one is the host's: only a request for that one, or for none, is met.
	if (*display) {
		const Layout &at = ansi ? narrow_layout : wide_layout;
		const auto area = std::as_const(objects).nonclient_metrics().monitor(*display).area;
		const uint32_t fields = wanted ? call.load<uint32_t>(wanted + at.fields) : 0;
		return (fields & width_field && call.load<int32_t>(wanted + at.width) != area.right - area.left) ||
			(fields & height_field && call.load<int32_t>(wanted + at.height) != area.bottom - area.top) ? bad_mode : 0;
	}
	std::optional<ScreenMode> mode;
	if (wanted) {
		const Layout &at = ansi ? narrow_layout : wide_layout;
		if (call.load<uint16_t>(wanted + at.size) < at.whole)
			return bad_parameter;
		const uint32_t fields = call.load<uint32_t>(wanted + at.fields);
		const auto &metrics = std::as_const(objects).nonclient_metrics();
		ScreenMode asked = chosen_mode.value_or(ScreenMode{metrics.screen_x, metrics.screen_y, 32});
		if (fields & width_field && call.load<int32_t>(wanted + at.width))
			asked.width = call.load<int32_t>(wanted + at.width);
		if (fields & height_field && call.load<int32_t>(wanted + at.height))
			asked.height = call.load<int32_t>(wanted + at.height);
		if (fields & bits_field && call.load<int32_t>(wanted + at.bits))
			asked.bits = call.load<int32_t>(wanted + at.bits) == 24 ? 32 : call.load<int32_t>(wanted + at.bits) == 15 ? 16 : call.load<int32_t>(wanted + at.bits);
		const auto modes = screen_modes();
		if (std::none_of(modes.begin(), modes.end(), [&](const ScreenMode &one) {
				return one.width == asked.width && one.height == asked.height && one.bits == asked.bits;
			}))
			return bad_mode;
		const auto own = own_screen();
		if (asked.width != own.first || asked.height != own.second || asked.bits != 32)
			mode = asked;
	}
	if (flags & only_test)
		return 0;
	if (!screen_before)
		screen_before = own_screen();
	chosen_mode = mode;
	if (presentation.screen_mode)
		presentation.screen_mode(mode ? std::optional(std::pair{mode->width, mode->height}) : std::nullopt);
	refresh_screen();
	return 0;
}

void NativeWindows::register_screen_modes(ApiRegistry &registry)
{
	registry.add("EnumDisplaySettingsW", 3, [this](ApiCall &call) { tell_screen_mode(call, false); });
	registry.add("EnumDisplaySettingsExW", 4, [this](ApiCall &call) { tell_screen_mode(call, false); });
	registry.add("EnumDisplaySettingsA", 3, [this](ApiCall &call) { tell_screen_mode(call, true); });
	registry.add("EnumDisplaySettingsExA", 4, [this](ApiCall &call) { tell_screen_mode(call, true); });
	registry.add("ChangeDisplaySettingsW", 2, [this](ApiCall &call) { call.ret(uint32_t(change_screen_mode(call, 0, call[0], call.u32(1), false))); });
	registry.add("ChangeDisplaySettingsA", 2, [this](ApiCall &call) { call.ret(uint32_t(change_screen_mode(call, 0, call[0], call.u32(1), true))); });
	registry.add("ChangeDisplaySettingsExW", 5, [this](ApiCall &call) { call.ret(uint32_t(change_screen_mode(call, call[0], call[1], call.u32(3), false))); });
	registry.add("ChangeDisplaySettingsExA", 5, [this](ApiCall &call) { call.ret(uint32_t(change_screen_mode(call, call[0], call[1], call.u32(3), true))); });
}

}
