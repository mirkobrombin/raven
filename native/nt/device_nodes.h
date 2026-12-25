#pragma once

#include "api.h"
#include "device_tree.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// What the functions of cfgmgr32.dll have in common: their answers, and the numbers programs know the devices by.

namespace raven {

class NativeRegistry;

enum Answer : uint32_t {
	success = 0, invalid_pointer = 3, invalid_flag = 4, invalid_node = 5, no_such_node = 0xd, buffer_small = 0x1a, invalid_identifier = 0x1e, failure = 0x13, no_such_value = 0x25,
	no_such_interface = 0x37,
};

inline std::u16string lowered(std::u16string_view name)
{
	std::u16string lower(name);
	for (auto &letter : lower)
		if (letter >= u'A' && letter <= u'Z')
			letter = char16_t(letter + 32);
	return lower;
}

// The devices of this moment. A device keeps its number, which programs hold on to, while the process lasts.
class DeviceNodes {
public:
	std::shared_ptr<const std::vector<HostDevice>> devices()
	{
		const std::lock_guard hold(guard);
		return read();
	}
	uint32_t number_of(std::u16string_view instance)
	{
		const std::lock_guard hold(guard);
		return number(instance);
	}
	const HostDevice *find(const std::vector<HostDevice> &tree, uint32_t node)
	{
		const std::lock_guard hold(guard);
		const auto found = std::find_if(tree.begin(), tree.end(), [&](const auto &device) { return number(device.instance) == node; });
		return found == tree.end() ? nullptr : &*found;
	}

private:
	uint32_t number(std::u16string_view instance)
	{
		return numbers.try_emplace(lowered(instance), uint32_t(numbers.size() + 1)).first->second;
	}
	// Hardware is looked at again when a second has passed, for controllers plugged in while the program runs.
	std::shared_ptr<const std::vector<HostDevice>> read()
	{
		const auto now = std::chrono::steady_clock::now();
		if (!current || now - taken > std::chrono::seconds(1)) {
			current = std::make_shared<const std::vector<HostDevice>>(read_device_tree());
			taken = now;
		}
		return current;
	}
	std::mutex guard;
	std::map<std::u16string, uint32_t> numbers;
	std::shared_ptr<const std::vector<HostDevice>> current;
	std::chrono::steady_clock::time_point taken;
};

using Nodes = std::shared_ptr<DeviceNodes>;

inline Guid guid_at(ApiCall &call, uint64_t address)
{
	Guid guid;
	const auto bytes = call.read(address, guid.size());
	std::copy(bytes.begin(), bytes.end(), guid.begin());
	return guid;
}

inline std::vector<uint8_t> characters(std::u16string_view value, bool wide)
{
	if (!wide) {
		const auto narrow = to_utf8(value);
		return {narrow.begin(), narrow.end()};
	}
	std::vector<uint8_t> bytes(value.size() * 2);
	std::memcpy(bytes.data(), value.data(), bytes.size());
	return bytes;
}

// Gives characters, the ends of texts among them, to a buffer of so many characters.
inline uint32_t give_text(ApiCall &call, std::u16string_view value, bool wide, uint64_t buffer, uint32_t room)
{
	const auto bytes = characters(value, wide);
	if (!buffer)
		return invalid_pointer;
	if (bytes.size() / (wide ? 2 : 1) > room)
		return buffer_small;
	call.write(buffer, bytes);
	return success;
}

// The settings beside the tree: classes, keys, the profile of the hardware and requests of a change. Resources: sets of them, and ranges.
void register_device_settings_api(ApiRegistry &registry, NativeRegistry &hive, const Nodes &nodes);
void register_device_resources_api(ApiRegistry &registry, const Nodes &nodes);

}
