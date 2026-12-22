#include "gamepad.h"

#include <algorithm>
#include <cstring>
#include <linux/input.h>

namespace raven {

namespace {

constexpr uint16_t vendor_sony = 0x054c, vendor_nintendo = 0x057e;

}

bool InputDescription::controller() const
{
	const auto any = [this](size_t from, size_t to) { return std::find(keys.begin() + from, keys.begin() + to, true) != keys.begin() + to; };
	if (!axes[ABS_X] || !axes[ABS_Y] || keys[BTN_LEFT] || keys[BTN_TOUCH] || keys[BTN_TOOL_PEN] || keys[BTN_TOOL_FINGER])
		return false;
	return any(BTN_JOYSTICK, BTN_DIGI) || any(BTN_TRIGGER_HAPPY, BTN_TRIGGER_HAPPY + 40);
}

bool InputDescription::standard() const
{
	return controller() && keys[BTN_SOUTH] && keys[BTN_EAST] && keys[BTN_TL] && keys[BTN_TR] && keys[BTN_START] &&
		((axes[ABS_RX] && axes[ABS_RY]) || (axes[ABS_Z] && axes[ABS_RZ]));
}

Gamepad::Gamepad(InputDescription given) : description(std::move(given))
{
	const auto has = [this](uint16_t code) { return description.axes[code].has_value(); };
	// Most drivers report the right stick as RX and RY and the triggers as Z and RZ; the ones that follow the HID usages of the device
	// report the right stick as Z and RZ and the triggers as the brake and the gas.
	const bool usages = !has(ABS_RX) || !has(ABS_RY);
	right_x = usages ? ABS_Z : ABS_RX;
	right_y = usages ? ABS_RZ : ABS_RY;
	left_trigger = usages ? ABS_BRAKE : ABS_Z;
	right_trigger = usages ? ABS_GAS : ABS_RZ;
	// The drivers of Sony's and Nintendo's controllers name the buttons by their place, the others by the letter on them.
	const bool places = description.vendor == vendor_sony || description.vendor == vendor_nintendo;
	button_x = places ? BTN_WEST : BTN_X;
	button_y = places ? BTN_NORTH : BTN_Y;
	for (size_t code = 0; code < values.size(); ++code)
		if (const auto &range = description.axes[code])
			values[code] = int32_t((int64_t(range->low) + range->high) / 2);
	for (const uint16_t code : {left_trigger, right_trigger})
		if (description.standard() && has(code))
			values[code] = description.axes[code]->low;
}

void Gamepad::key(uint16_t code, bool down)
{
	if (code >= keys.size() || keys[code] == down)
		return;
	keys[code] = down;
	++sequence;
}

void Gamepad::axis(uint16_t code, int32_t value)
{
	if (code >= values.size() || values[code] == value)
		return;
	values[code] = value;
	++sequence;
}

int32_t Gamepad::scaled(uint16_t code) const
{
	const auto &range = description.axes[code];
	if (!range || range->high <= range->low)
		return 0x8000;
	const int64_t span = int64_t(range->high) - range->low;
	return int32_t((std::clamp<int64_t>(int64_t(values[code]) - range->low, 0, span) * 65535 + span / 2) / span);
}

int32_t Gamepad::hat(uint16_t code) const
{
	// The directions of a hat, by its x and y from -1 to 1, y growing downwards.
	static constexpr int32_t directions[3][3] = {{31500, 0, 4500}, {27000, -1, 9000}, {22500, 18000, 13500}};
	int x = std::clamp(values[code], -1, 1), y = std::clamp(values[code + 1], -1, 1);
	if (code == ABS_HAT0X && !description.axes[ABS_HAT0X]) {
		x = int(keys[BTN_DPAD_RIGHT]) - int(keys[BTN_DPAD_LEFT]);
		y = int(keys[BTN_DPAD_DOWN]) - int(keys[BTN_DPAD_UP]);
	}
	return directions[y + 1][x + 1];
}

}
