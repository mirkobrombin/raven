#include "gamepad.h"
#include "kernel_context.h"

#include <algorithm>
#include <array>
#include <cstring>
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
		call.ret(0);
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
	// XInputGetKeystroke(player, reserved, XINPUT_KEYSTROKE): the buttons that went down or up since it was last asked, one at a time.
	registry.add("XInputGetKeystroke", 3, [shared](ApiCall &call) {
		constexpr uint32_t any = 0xff, empty = 4306;
		static constexpr std::pair<uint16_t, uint16_t> keys[] = {{0x1000, 0x5800}, {0x2000, 0x5801}, {0x4000, 0x5802}, {0x8000, 0x5803},
			{0x0200, 0x5804}, {0x0100, 0x5805}, {0x0001, 0x5810}, {0x0002, 0x5811}, {0x0004, 0x5812}, {0x0008, 0x5813}, {0x0010, 0x5814},
			{0x0020, 0x5815}, {0x0040, 0x5816}, {0x0080, 0x5817}};
		const uint32_t asked = call.u32(0);
		if ((asked >= 4 && asked != any) || !call[2])
			return call.ret(bad_arguments);
		bool connected = false, rumble;
		const std::lock_guard guard(shared->lock);
		for (uint32_t player = asked == any ? 0 : asked; player < (asked == any ? 4 : asked + 1); ++player) {
			const auto found = read_player(player, rumble);
			if (!found)
				continue;
			connected = true;
			auto &pressed = shared->pressed[player];
			const uint16_t now = shared->enabled ? found->first.buttons : 0;
			for (const auto &[bit, key] : keys) {
				if ((pressed ^ now) & bit) {
					pressed ^= bit;
					// XINPUT_KEYSTROKE: the key, no character, down (1) or up (2), and the player.
					const uint16_t words[4] = {key, 0, uint16_t(now & bit ? 1 : 2), uint16_t(player)};
					call.write(call[2], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(words), sizeof words));
					return call.ret(0);
				}
			}
		}
		call.ret(connected ? empty : not_connected);
	});
	// A controller has no headset: the sound devices of a connected one are none.
	registry.add("XInputGetDSoundAudioDeviceGuids", 3, [](ApiCall &call) {
		bool rumble;
		if (call.u32(0) >= 4 || !call[1] || !call[2])
			return call.ret(bad_arguments);
		if (!read_player(call.u32(0), rumble))
			return call.ret(not_connected);
		for (const uint64_t guid : {call[1], call[2]})
			call.write(guid, std::vector<uint8_t>(16, 0));
		call.ret(0);
	});
	registry.add("XInputGetAudioDeviceIds", 5, [](ApiCall &call) {
		bool rumble;
		if (call.u32(0) >= 4)
			return call.ret(bad_arguments);
		if (!read_player(call.u32(0), rumble))
			return call.ret(not_connected);
		for (const size_t count : {size_t(2), size_t(4)})
			if (call[count])
				call.store<uint32_t>(call[count], 0);
		call.ret(0);
	});
	// ravenhost.dll's calls for winmm.dll and DirectInput (raven_gamepad.h).
	registry.add("RavenGamepadRead", 2, [](ApiCall &call) {
		const auto pad = read_gamepad(call.u32(0));
		if (pad && call[1])
			call.store<RavenGamepad>(call[1], *pad);
		call.ret(pad.has_value());
	});
	registry.add("RavenGamepadRumble", 3, [](ApiCall &call) {
		call.ret(rumble_gamepad(call.u32(0), uint16_t(std::min<uint32_t>(call.u32(1), 65535)), uint16_t(std::min<uint32_t>(call.u32(2), 65535))));
	});
}

}
