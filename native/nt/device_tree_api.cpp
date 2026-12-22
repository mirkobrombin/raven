#include "device_tree.h"
#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

// cfgmgr32.dll over the host's devices.

namespace raven {

namespace {

enum Answer : uint32_t {
	success = 0, invalid_pointer = 3, invalid_flag = 4, no_such_node = 0xd, buffer_small = 0x1a, invalid_identifier = 0x1e, failure = 0x13, no_such_value = 0x25,
	no_such_interface = 0x37,
};

constexpr Guid device_group{0x4e, 0x25, 0x5c, 0xa4, 0x1c, 0xdf, 0xfd, 0x4e, 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0};
constexpr Guid relation_group{0xc5, 0xa6, 0x40, 0x43, 0xfa, 0x93, 0x06, 0x47, 0x97, 0x2c, 0x7b, 0x64, 0x80, 0x08, 0xa5, 0xa7};
constexpr Guid identity_group{0xc8, 0x4f, 0xc3, 0x78, 0x4a, 0x10, 0xca, 0x4a, 0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57};
constexpr Guid presence_group{0x7e, 0x94, 0x0b, 0x54, 0x40, 0x8b, 0xbc, 0x45, 0xa8, 0xa2, 0x6a, 0x0b, 0x89, 0x4c, 0xbd, 0xa2};
constexpr Guid driver_group{0xdd, 0x65, 0xb8, 0xa8, 0x3d, 0x2e, 0x94, 0x40, 0xad, 0x97, 0xe5, 0x93, 0xa7, 0x0c, 0x75, 0xd6};
constexpr Guid name_group{0x30, 0xf1, 0x25, 0xb7, 0xef, 0x47, 0x1a, 0x10, 0xa5, 0xf1, 0x02, 0x60, 0x8c, 0x9e, 0xeb, 0xac};
constexpr Guid interface_group{0x6e, 0x51, 0x6e, 0x02, 0x14, 0xb8, 0x4b, 0x41, 0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22};
constexpr Guid pci_bus{0xb4, 0xe3, 0xeb, 0xc8, 0x04, 0x36, 0xd1, 0x11, 0xa3, 0x2a, 0x00, 0xc0, 0x4f, 0xa3, 0x59, 0xf0};

enum ValueType : uint32_t { byte_boolean = 0x11, whole_number = 7, identifier = 0xd, text = 0x12, texts = 0x2012, file_time = 0x10 };

struct DeviceValue {
	uint32_t type;
	std::vector<uint8_t> bytes;
};

DeviceValue text_value(std::u16string_view value)
{
	std::vector<uint8_t> bytes((value.size() + 1) * 2);
	std::memcpy(bytes.data(), value.data(), value.size() * 2);
	return {text, std::move(bytes)};
}

DeviceValue number_value(uint32_t value)
{
	std::vector<uint8_t> bytes(4);
	std::memcpy(bytes.data(), &value, 4);
	return {whole_number, std::move(bytes)};
}

std::u16string joined(const std::vector<std::u16string> &list)
{
	std::u16string all;
	for (const auto &item : list)
		all += item + u'\0';
	return all;
}

// The end of the list adds a character after that of its last text.
DeviceValue texts_value(const std::vector<std::u16string> &list)
{
	auto value = text_value(joined(list));
	value.type = texts;
	return value;
}

DeviceValue guid_value(const Guid &guid) { return {identifier, {guid.begin(), guid.end()}}; }

std::u16string lowered(std::u16string_view name)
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

// A property of the group all devices have, by the number it has there.
std::optional<DeviceValue> common_property(const HostDevice &device, uint32_t property)
{
	const bool pci = device.instance.starts_with(u"PCI\\");
	switch (property) {
	case 2: return text_value(device.description);
	case 3: return texts_value(device.hardware);
	case 4: return device.compatible.empty() ? std::nullopt : std::optional(texts_value(device.compatible));
	case 9: return text_value(device.setup->name);
	case 10: return guid_value(device.setup->guid);
	case 11: return text_value(device.driver);
	case 12: return number_value(0);
	case 13: return text_value(device.maker);
	case 14: return device.name.empty() ? std::nullopt : std::optional(text_value(device.name));
	case 15: return device.location.empty() ? std::nullopt : std::optional(text_value(device.location));
	case 17: return number_value(device.setup->name == u"HIDClass" ? 0xa0 : 0);
	case 21: return pci ? std::optional(guid_value(pci_bus)) : std::nullopt;
	case 22: return pci ? std::optional(number_value(5)) : std::nullopt;
	case 23: return pci ? std::optional(number_value(device.bus)) : std::nullopt;
	case 24: return text_value(device.instance.substr(0, device.instance.find(u'\\')));
	case 30: return number_value(device.address);
	case 36: return number_value(0);
	default: return std::nullopt;
	}
}
