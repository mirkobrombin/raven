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
