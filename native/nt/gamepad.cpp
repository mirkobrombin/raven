#include "gamepad.h"

#include <algorithm>
#include <cstdlib>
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

XInputPad Gamepad::xinput() const
{
	XInputPad pad;
	const int32_t direction = hat(ABS_HAT0X);
	const auto points = [direction](int32_t towards) {
		const int32_t apart = std::abs(direction - towards);
		return direction >= 0 && std::min(apart, 36000 - apart) < 9000;
	};
	const std::pair<bool, uint16_t> buttons[] = {{points(0), 0x0001}, {points(18000), 0x0002}, {points(27000), 0x0004}, {points(9000), 0x0008},
		{keys[BTN_START], 0x0010}, {keys[BTN_SELECT], 0x0020}, {keys[BTN_THUMBL], 0x0040}, {keys[BTN_THUMBR], 0x0080}, {keys[BTN_TL], 0x0100},
		{keys[BTN_TR], 0x0200}, {keys[BTN_MODE], 0x0400}, {keys[BTN_SOUTH], 0x1000}, {keys[BTN_EAST], 0x2000}, {keys[button_x], 0x4000},
		{keys[button_y], 0x8000}};
	for (const auto &[down, bit] : buttons)
		if (down)
			pad.buttons |= bit;
	// Triggers that are only buttons are pulled all the way.
	pad.left_trigger = description.axes[left_trigger] ? uint8_t(scaled(left_trigger) >> 8) : keys[BTN_TL2] ? 255 : 0;
	pad.right_trigger = description.axes[right_trigger] ? uint8_t(scaled(right_trigger) >> 8) : keys[BTN_TR2] ? 255 : 0;
	// Up is the larger value here, and down in the device.
	pad.left_x = int16_t(scaled(ABS_X) - 0x8000);
	pad.left_y = int16_t(0x7fff - scaled(ABS_Y));
	pad.right_x = int16_t(scaled(right_x) - 0x8000);
	pad.right_y = int16_t(0x7fff - scaled(right_y));
	return pad;
}

// A joystick, wheel or pad of another kind: its axes, buttons and hats in the order of their codes.
RavenGamepad Gamepad::joystick(RavenGamepad pad) const
{
	static constexpr uint16_t places[RAVEN_AXES] = {ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ, ABS_THROTTLE, ABS_RUDDER};
	for (uint32_t place = 0; place < RAVEN_AXES; ++place)
		if (description.axes[places[place]]) {
			pad.axes[place] = scaled(places[place]);
			pad.axis_mask |= uint16_t(1U << place);
		}
	// A wheel's own axes take the places its device leaves free.
	for (const uint16_t code : {uint16_t(ABS_WHEEL), uint16_t(ABS_GAS), uint16_t(ABS_BRAKE)})
		for (uint32_t place = 0; description.axes[code] && place < RAVEN_AXES; ++place)
			if (!(pad.axis_mask >> place & 1)) {
				pad.axes[place] = scaled(code);
				pad.axis_mask |= uint16_t(1U << place);
				break;
			}
	const auto put_buttons = [&](size_t from, size_t to) {
		for (size_t code = from; code < to; ++code)
			if (description.keys[code] && pad.button_count < 128) {
				if (keys[code])
					pad.buttons[pad.button_count / 32] |= 1U << (pad.button_count % 32);
				++pad.button_count;
			}
	};
	put_buttons(BTN_JOYSTICK, BTN_DIGI);
	put_buttons(BTN_MISC, BTN_MOUSE);
	put_buttons(BTN_TRIGGER_HAPPY, BTN_TRIGGER_HAPPY + 40);
	for (uint16_t code = ABS_HAT0X; code <= ABS_HAT3X; code = uint16_t(code + 2))
		if (description.axes[code] || (code == ABS_HAT0X && description.keys[BTN_DPAD_UP]))
			pad.hats[pad.hat_count++] = hat(code);
	return pad;
}

RavenGamepad Gamepad::directinput() const
{
	RavenGamepad pad{};
	pad.sequence = sequence;
	pad.flags = (description.standard() ? RAVEN_GAMEPAD_STANDARD : 0) | (description.rumble ? RAVEN_GAMEPAD_RUMBLE : 0);
	pad.vendor = description.vendor;
	pad.product = description.product;
	pad.version = description.version;
	for (size_t i = 0; i < std::min<size_t>(description.name.size(), 63); ++i)
		pad.name[i] = uint8_t(description.name[i]) < 0x80 ? uint8_t(description.name[i]) : '?';
	const auto put_axis = [&pad](uint32_t place, int32_t value) {
		pad.axes[place] = value;
		pad.axis_mask |= uint16_t(1U << place);
	};
	const auto put_button = [&pad](bool down) {
		if (pad.button_count == 128)
			return;
		if (down)
			pad.buttons[pad.button_count / 32] |= 1U << (pad.button_count % 32);
		++pad.button_count;
	};
	if (description.standard()) {
		pad.hat_count = 1;
		pad.hats[0] = hat(ABS_HAT0X);
		put_axis(RAVEN_AXIS_X, scaled(ABS_X));
		put_axis(RAVEN_AXIS_Y, scaled(ABS_Y));
		const auto state = xinput();
		if (description.vendor == vendor_sony) {
			// The order a PlayStation controller has on Windows: square, cross, circle, triangle, and the triggers as axes of their own.
			put_axis(RAVEN_AXIS_Z, scaled(right_x));
			put_axis(RAVEN_AXIS_RZ, scaled(right_y));
			put_axis(RAVEN_AXIS_RX, state.left_trigger * 257);
			put_axis(RAVEN_AXIS_RY, state.right_trigger * 257);
			for (const uint16_t code : {uint16_t(BTN_WEST), uint16_t(BTN_SOUTH), uint16_t(BTN_EAST), uint16_t(BTN_NORTH), uint16_t(BTN_TL), uint16_t(BTN_TR),
					 uint16_t(BTN_TL2), uint16_t(BTN_TR2), uint16_t(BTN_SELECT), uint16_t(BTN_START), uint16_t(BTN_THUMBL), uint16_t(BTN_THUMBR), uint16_t(BTN_MODE)})
				put_button(keys[code]);
			return pad;
		}
		// An Xbox controller's: the triggers pull one axis from its middle to either end.
		put_axis(RAVEN_AXIS_RX, scaled(right_x));
		put_axis(RAVEN_AXIS_RY, scaled(right_y));
		put_axis(RAVEN_AXIS_Z, std::clamp(0x8000 + (int32_t(state.left_trigger) - state.right_trigger) * 128, 0, 65535));
		for (const uint16_t code : {uint16_t(BTN_SOUTH), uint16_t(BTN_EAST), button_x, button_y, uint16_t(BTN_TL), uint16_t(BTN_TR), uint16_t(BTN_SELECT),
				 uint16_t(BTN_START), uint16_t(BTN_THUMBL), uint16_t(BTN_THUMBR)})
			put_button(keys[code]);
		return pad;
	}
	return joystick(pad);
}

}
