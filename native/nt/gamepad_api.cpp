#include "gamepad.h"
#include "kernel_context.h"

#include <cstring>
#include <deque>
#include <memory>
#include <mutex>

// XInput over the host's controllers, and what winmm.dll's joystick calls and DirectInput read them with.

namespace raven {

void register_gamepad_api(ApiRegistry &registry)
{
	constexpr uint32_t not_connected = 1167, bad_arguments = 160;
	struct Shared {
		std::mutex lock;
		// XInputEnable(FALSE): the program hears of no input and its motors rest, as when its window is in the background.
		bool enabled = true;
		struct Motors { uint16_t low = 0, high = 0; };
		std::array<Motors, 4> motors{};
		std::array<uint16_t, 4> pressed{};
	};
	const auto shared = std::make_shared<Shared>();
	// XINPUT_STATE: the number of the change, then the gamepad. XInputGetStateEx, which has no name of its own in xinput1_3.dll, also
	// tells of the guide button.
	const auto state = [shared](ApiCall &call, bool guide) {
		if (call.u32(0) >= 4 || !call[1])
			return call.ret(bad_arguments);
		bool rumble;
		auto found = read_player(call.u32(0), rumble);
		if (!found)
			return call.ret(not_connected);
		const std::lock_guard guard(shared->lock);
		if (!shared->enabled)
			found->first = {};
		if (!guide)
			found->first.buttons &= uint16_t(~0x0400);
		call.store<uint32_t>(call[1], found->second);
		call.store<XInputPad>(call[1] + 4, found->first);
		call.ret(0);
	};
	registry.add("XInputGetState", 2, [state](ApiCall &call) { state(call, false); });
	registry.add("XInputGetStateEx", 2, [state](ApiCall &call) { state(call, true); });
	registry.add("XInputSetState", 2, [shared](ApiCall &call) {
		bool rumble;
		if (call.u32(0) >= 4 || !call[1])
			return call.ret(bad_arguments);
		if (!read_player(call.u32(0), rumble))
			return call.ret(not_connected);
		const std::lock_guard guard(shared->lock);
		auto &motors = shared->motors[call.u32(0)];
		const Shared::Motors wanted{call.load<uint16_t>(call[1]), call.load<uint16_t>(call[1] + 2)};
		if (shared->enabled && (wanted.low != motors.low || wanted.high != motors.high))
			rumble_player(call.u32(0), wanted.low, wanted.high);
		motors = wanted;
		call.ret(0);
	});
	registry.add("XInputEnable", 1, [shared](ApiCall &call) {
		const std::lock_guard guard(shared->lock);
		if (shared->enabled == (call.u32(0) != 0))
			return;
		shared->enabled = call.u32(0) != 0;
		for (uint32_t player = 0; player < 4; ++player)
			if (const auto &motors = shared->motors[player]; motors.low || motors.high)
				rumble_player(player, shared->enabled ? motors.low : 0, shared->enabled ? motors.high : 0);
	});
	// XINPUT_CAPABILITIES: a gamepad (type and subtype 1), what it can do, then every button and the full range of each control.
	registry.add("XInputGetCapabilities", 3, [](ApiCall &call) {
		bool rumble = false;
		if (call.u32(0) >= 4 || !call[2] || call.u32(1) > 1)
			return call.ret(bad_arguments);
		if (!read_player(call.u32(0), rumble))
			return call.ret(not_connected);
		const uint16_t speed = rumble ? 0xffff : 0;
		const uint16_t words[10] = {0x0101, uint16_t(rumble ? 1 : 0), 0xf3ff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, speed, speed};
		call.write(call[2], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(words), sizeof words));
		call.ret(0);
	});
	// The battery of a controller (type 0) is not looked at: it reads as wired and full, and a headset (type 1) as not there.
	registry.add("XInputGetBatteryInformation", 3, [](ApiCall &call) {
		bool rumble;
		if (call.u32(0) >= 4 || !call[2] || call.u32(1) > 1)
			return call.ret(bad_arguments);
		if (!read_player(call.u32(0), rumble))
			return call.ret(not_connected);
		call.store<uint16_t>(call[2], call.u32(1) ? 0 : 0x0301);
		call.ret(0);
	});
}

}
