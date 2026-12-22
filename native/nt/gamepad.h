#pragma once

#include "raven_gamepad.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace raven {

// What the host says of an input device: its identity, the keys it has and the range of its axes, by the codes of linux/input.h.
struct InputDescription {
	struct Range { int32_t low = 0, high = 0; };
	uint16_t vendor = 0, product = 0, version = 0;
	std::string name;
	std::vector<bool> keys = std::vector<bool>(0x300);
	std::array<std::optional<Range>, 0x40> axes{};
	bool rumble = false;
	// Whether it is a controller at all: buttons of a gamepad or a joystick and a stick, and no tablet or mouse.
	bool controller() const;
	// Whether it has everything an Xbox controller has.
	bool standard() const;
};

// XINPUT_GAMEPAD.
struct XInputPad {
	uint16_t buttons = 0;
	uint8_t left_trigger = 0, right_trigger = 0;
	int16_t left_x = 0, left_y = 0, right_x = 0, right_y = 0;
	bool operator==(const XInputPad &) const = default;
};
static_assert(sizeof(XInputPad) == 12);

// A controller: the events of its device, and what they come to for XInput and for DirectInput.
class Gamepad {
public:
	explicit Gamepad(InputDescription description);
	void key(uint16_t code, bool down);
	void axis(uint16_t code, int32_t value);
	XInputPad xinput() const;
	RavenGamepad directinput() const;
	const InputDescription description;
	uint32_t sequence = 1;

private:
	// The value of an axis between its ends, from 0 to 65535; its middle when the device has no such axis.
	int32_t scaled(uint16_t code) const;
	int32_t hat(uint16_t code) const;
	RavenGamepad joystick(RavenGamepad pad) const;
	std::vector<bool> keys = std::vector<bool>(0x300);
	std::array<int32_t, 0x40> values{};
	// The codes of the right stick and of the triggers, which drivers place differently, and of the buttons Xbox calls X and Y.
	uint16_t right_x, right_y, left_trigger, right_trigger, button_x, button_y;
};

// The controllers of the host, or the recorded one RAVEN_GAMEPAD_RECORDING names; every call first takes the events that have come.
// The controllers in their places, an empty one for a place with none.
std::optional<RavenGamepad> read_gamepad(uint32_t place);
// The controller of a player, 0 to 3: the standard ones, each keeping its number until it is unplugged; and its sequence.
std::optional<std::pair<XInputPad, uint32_t>> read_player(uint32_t player, bool &rumble);
bool rumble_gamepad(uint32_t place, uint16_t low, uint16_t high);
bool rumble_player(uint32_t player, uint16_t low, uint16_t high);

}
