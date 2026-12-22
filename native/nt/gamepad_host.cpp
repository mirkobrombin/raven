#include "gamepad.h"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <linux/input.h>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

// The controllers the host's kernel has, read from its event devices.

namespace raven {

namespace {

// A device's bits of one kind, as the EVIOCG calls fill them.
template<size_t count> struct Bits {
	std::array<uint8_t, (count + 7) / 8> bytes{};
	bool operator[](size_t index) const { return bytes[index / 8] >> (index % 8) & 1; }
};

class OpenGamepad {
public:
	OpenGamepad(int descriptor, bool writable, InputDescription description) : pad(std::move(description)), descriptor(descriptor), writable(writable)
	{
		synchronize();
	}
	~OpenGamepad()
	{
		if (descriptor >= 0)
			::close(descriptor);
	}
	OpenGamepad(const OpenGamepad &) = delete;
	OpenGamepad &operator=(const OpenGamepad &) = delete;

	// Takes the events that have come; false when the device is gone.
	bool update()
	{
		input_event events[64];
		while (descriptor >= 0) {
			const auto size = ::read(descriptor, events, sizeof events);
			if (size < 0)
				return errno == EAGAIN || errno == EINTR;
			for (size_t i = 0; i < size_t(size) / sizeof(input_event); ++i) {
				const auto &event = events[i];
				if (event.type == EV_SYN && event.code == SYN_DROPPED)
					synchronize();
				else if (event.type == EV_KEY)
					pad.key(event.code, event.value != 0);
				else if (event.type == EV_ABS)
					pad.axis(event.code, event.value);
			}
		}
		return true;
	}
	bool rumble(uint16_t low, uint16_t high)
	{
		if (!pad.description.rumble || !writable)
			return false;
		// One effect, written over with each change, long enough to last until the next.
		effect.type = FF_RUMBLE;
		effect.u.rumble.strong_magnitude = low;
		effect.u.rumble.weak_magnitude = high;
		effect.replay.length = 0xffff;
		if (::ioctl(descriptor, EVIOCSFF, &effect) < 0)
			return false;
		input_event play{};
		play.type = EV_FF;
		play.code = uint16_t(effect.id);
		play.value = low || high;
		return ::write(descriptor, &play, sizeof play) == ssize_t(sizeof play);
	}

	Gamepad pad;

private:
	// The state as it is now, for a device just opened or whose events the kernel had to drop.
	void synchronize()
	{
		if (descriptor < 0)
			return;
		Bits<KEY_CNT> down;
		if (::ioctl(descriptor, EVIOCGKEY(sizeof down.bytes), down.bytes.data()) >= 0)
			for (uint16_t code = 0; code < KEY_CNT; ++code)
				pad.key(code, down[code]);
		for (uint16_t code = 0; code < ABS_CNT; ++code)
			if (input_absinfo info{}; pad.description.axes[code] && ::ioctl(descriptor, EVIOCGABS(code), &info) >= 0)
				pad.axis(code, info.value);
	}

	const int descriptor;
	const bool writable;
	ff_effect effect = [] { ff_effect made{}; made.id = -1; return made; }();
};

}

}
