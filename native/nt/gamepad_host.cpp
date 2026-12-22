#include "gamepad.h"

#include <algorithm>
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
#include <tuple>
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
			if (size <= 0)
				return size < 0 && (errno == EAGAIN || errno == EINTR);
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

std::unique_ptr<OpenGamepad> open_gamepad(const std::string &path)
{
	bool writable = true;
	int descriptor = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (descriptor < 0) {
		writable = false;
		descriptor = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	}
	if (descriptor < 0)
		return nullptr;
	InputDescription description;
	Bits<KEY_CNT> keys;
	Bits<ABS_CNT> axes;
	Bits<FF_CNT> effects;
	input_id identity{};
	char name[128] = {};
	::ioctl(descriptor, EVIOCGBIT(EV_KEY, sizeof keys.bytes), keys.bytes.data());
	::ioctl(descriptor, EVIOCGBIT(EV_ABS, sizeof axes.bytes), axes.bytes.data());
	::ioctl(descriptor, EVIOCGBIT(EV_FF, sizeof effects.bytes), effects.bytes.data());
	::ioctl(descriptor, EVIOCGID, &identity);
	::ioctl(descriptor, EVIOCGNAME(sizeof name - 1), name);
	description.vendor = identity.vendor;
	description.product = identity.product;
	description.version = identity.version;
	description.name = name;
	description.rumble = effects[FF_RUMBLE];
	for (size_t code = 0; code < KEY_CNT; ++code)
		description.keys[code] = keys[code];
	for (uint16_t code = 0; code < ABS_CNT; ++code)
		if (input_absinfo info{}; axes[code] && ::ioctl(descriptor, EVIOCGABS(code), &info) >= 0)
			description.axes[code] = InputDescription::Range{info.minimum, info.maximum};
	if (!description.controller()) {
		::close(descriptor);
		return nullptr;
	}
	return std::make_unique<OpenGamepad>(descriptor, writable, std::move(description));
}

// A controller from a text file instead of a device: "device VENDOR PRODUCT NAME", then its "key CODE" and "axis CODE LOW HIGH" lines, then
// "press CODE", "release CODE" and "move CODE VALUE" for the state it is in. The codes are linux/input.h's, all numbers may be hexadecimal.
std::unique_ptr<OpenGamepad> recorded_gamepad(const char *path)
{
	std::ifstream file(path);
	InputDescription description;
	std::vector<std::tuple<std::string, uint32_t, int32_t>> state;
	for (std::string line; std::getline(file, line);) {
		std::istringstream words(line);
		std::string kind, first, second, third;
		words >> kind >> first >> second;
		const auto number = [](const std::string &text) { return int32_t(std::strtol(text.c_str(), nullptr, 0)); };
		const auto code = uint32_t(number(first));
		if (kind == "device") {
			description.vendor = uint16_t(code);
			description.product = uint16_t(number(second));
			std::getline(words >> std::ws, description.name);
		} else if (kind == "key" && code < KEY_CNT) {
			description.keys[code] = true;
		} else if (kind == "axis" && code < ABS_CNT && words >> third) {
			description.axes[code] = InputDescription::Range{number(second), number(third)};
		} else if (kind == "press" || kind == "release" || kind == "move") {
			state.push_back({kind, code, number(second)});
		}
	}
	if (!description.controller())
		return nullptr;
	auto made = std::make_unique<OpenGamepad>(-1, false, std::move(description));
	for (const auto &[kind, code, value] : state)
		kind == "move" ? made->pad.axis(uint16_t(code), value) : made->pad.key(uint16_t(code), kind == "press");
	return made;
}

class GamepadSet {
public:
	// The controller in a place or of a player, brought up to date; null when there is none.
	OpenGamepad *at(uint32_t place)
	{
		refresh();
		return place < places.size() ? places[place].get() : nullptr;
	}
	OpenGamepad *player(uint32_t number)
	{
		refresh();
		return number < players.size() ? players[number] : nullptr;
	}
	std::mutex lock;

private:
	void refresh()
	{
		static const char *recording = std::getenv("RAVEN_GAMEPAD_RECORDING");
		const auto now = std::chrono::steady_clock::now();
		for (auto &place : places)
			if (place && !place->update()) {
				std::erase_if(opened, [&](const auto &entry) { return entry.second == place.get(); });
				std::replace(players.begin(), players.end(), place.get(), static_cast<OpenGamepad *>(nullptr));
				place.reset();
			}
		// A controller plugged in shows as a new device; the folder is looked at again every other second.
		if (looked && now - *looked < std::chrono::seconds(2))
			return;
		if (recording) {
			if (!looked)
				seat(recorded_gamepad(recording));
			looked = now;
			return;
		}
		looked = now;
		std::map<std::string, std::pair<ino_t, int64_t>> present;
		std::error_code error;
		for (const auto &entry : std::filesystem::directory_iterator("/dev/input", error)) {
			const auto name = entry.path().filename().string();
			struct stat status;
			if (!name.starts_with("event") || ::stat(entry.path().c_str(), &status))
				continue;
			// The change time tells a device apart from an earlier one of its name, and moves when the user is let in to it.
			const std::pair<ino_t, int64_t> identity{status.st_ino, int64_t(status.st_ctim.tv_sec) * 1000000000 + status.st_ctim.tv_nsec};
			present.emplace(name, identity);
			if (const auto known = seen.find(name); known != seen.end() && known->second == identity)
				continue;
			if (opened.contains(name))
				continue;
			if (auto made = open_gamepad(entry.path().string())) {
				opened[name] = made.get();
				seat(std::move(made));
			}
		}
		seen = std::move(present);
	}
	void seat(std::unique_ptr<OpenGamepad> made)
	{
		const auto place = std::find_if(places.begin(), places.end(), [](const auto &seated) { return !seated; });
		if (!made || place == places.end())
			return;
		if (made->pad.description.standard())
			if (const auto free = std::find(players.begin(), players.end(), static_cast<OpenGamepad *>(nullptr)); free != players.end())
				*free = made.get();
		*place = std::move(made);
	}

	std::array<std::unique_ptr<OpenGamepad>, RAVEN_GAMEPADS> places;
	std::array<OpenGamepad *, 4> players{};
	std::map<std::string, std::pair<ino_t, int64_t>> seen;
	// The controllers that are open, by the name of their device.
	std::map<std::string, OpenGamepad *> opened;
	std::optional<std::chrono::steady_clock::time_point> looked;
};

GamepadSet &gamepads()
{
	static GamepadSet set;
	return set;
}

}

std::optional<RavenGamepad> read_gamepad(uint32_t place)
{
	auto &set = gamepads();
	const std::lock_guard guard(set.lock);
	const auto *found = set.at(place);
	return found ? std::optional(found->pad.directinput()) : std::nullopt;
}

std::optional<std::pair<XInputPad, uint32_t>> read_player(uint32_t player, bool &rumble)
{
	auto &set = gamepads();
	const std::lock_guard guard(set.lock);
	const auto *found = set.player(player);
	if (!found)
		return std::nullopt;
	rumble = found->pad.description.rumble;
	return std::pair(found->pad.xinput(), found->pad.sequence);
}

bool rumble_gamepad(uint32_t place, uint16_t low, uint16_t high)
{
	auto &set = gamepads();
	const std::lock_guard guard(set.lock);
	auto *found = set.at(place);
	return found && found->rumble(low, high);
}

bool rumble_player(uint32_t player, uint16_t low, uint16_t high)
{
	auto &set = gamepads();
	const std::lock_guard guard(set.lock);
	auto *found = set.player(player);
	return found && found->rumble(low, high);
}

}
