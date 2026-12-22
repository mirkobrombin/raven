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

std::optional<DeviceValue> device_property(const std::vector<HostDevice> &tree, const HostDevice &device, const Guid &group, uint32_t property)
{
	const bool root = &device == &tree.front();
	if (group == identity_group && property == 256)
		return text_value(device.instance);
	if (group == relation_group && property == 2)
		return number_value(0x0180200a);
	if (group == relation_group && property == 3)
		return number_value(0);
	if (group == relation_group && property == 8)
		return root ? std::nullopt : std::optional(text_value(tree.front().instance));
	if (group == presence_group && (property == 5 || property == 6))
		return DeviceValue{byte_boolean, {uint8_t(property == 5 ? 0xff : 0)}};
	if (root)
		return std::nullopt;
	if (group == device_group)
		return common_property(device, property);
	if (group == name_group && property == 10)
		return text_value(device.name.empty() ? device.description : device.name);
	if (group == presence_group && property == 4)
		return text_value(device.name.empty() ? device.description : device.name);
	if (group == driver_group) {
		// The day the driver was made, 1 January 2025, its version, its name and who gives it.
		static constexpr uint64_t made = 133801632000000000ULL;
		if (property == 2) {
			std::vector<uint8_t> bytes(8);
			std::memcpy(bytes.data(), &made, 8);
			return DeviceValue{file_time, std::move(bytes)};
		}
		if (property == 3 || property == 4 || property == 9)
			return text_value(property == 3 ? device.driver_version : property == 4 ? device.description : device.driver_provider);
	}
	return std::nullopt;
}

// The groups and numbers of the properties a device may have.
std::vector<std::pair<Guid, uint32_t>> property_keys(const std::vector<HostDevice> &tree, const HostDevice &device)
{
	static constexpr std::pair<Guid, uint32_t> groups[] = {{name_group, 10}, {device_group, 36}, {identity_group, 256}, {relation_group, 8}, {presence_group, 6}, {driver_group, 9}};
	std::vector<std::pair<Guid, uint32_t>> keys;
	for (const auto &[group, last] : groups)
		for (uint32_t property = 2; property <= last; ++property)
			if (device_property(tree, device, group, property))
				keys.emplace_back(group, property);
	return keys;
}

Guid guid_at(ApiCall &call, uint64_t address)
{
	Guid guid;
	const auto bytes = call.read(address, guid.size());
	std::copy(bytes.begin(), bytes.end(), guid.begin());
	return guid;
}

// Gives a value to a buffer whose size is behind a pointer, in bytes.
uint32_t give(ApiCall &call, const std::vector<uint8_t> &bytes, uint64_t buffer, uint64_t size)
{
	const auto room = call.load<uint32_t>(size);
	call.store<uint32_t>(size, uint32_t(bytes.size()));
	if (room < bytes.size() || !buffer)
		return buffer_small;
	call.write(buffer, bytes);
	return success;
}

std::vector<uint8_t> characters(std::u16string_view value, bool wide)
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
uint32_t give_text(ApiCall &call, std::u16string_view value, bool wide, uint64_t buffer, uint32_t room)
{
	const auto bytes = characters(value, wide);
	if (!buffer)
		return invalid_pointer;
	if (bytes.size() / (wide ? 2 : 1) > room)
		return buffer_small;
	call.write(buffer, bytes);
	return success;
}

using Nodes = std::shared_ptr<DeviceNodes>;

void register_nodes(ApiRegistry &registry, const Nodes &nodes, const std::string &end, uint32_t more, bool wide)
{
	registry.add("CM_Locate_DevNode" + end, 3 + more, [nodes, wide](ApiCall &call) {
		if (!call[0]) {
			call.ret(invalid_pointer);
			return;
		}
		const auto tree = nodes->devices();
		// Without a name it is the root that is meant.
		const auto name = !call[1] ? tree->front().instance : wide ? call.wide(call[1], 256) : from_utf8(call.narrow(call[1], 256));
		const auto found = std::find_if(tree->begin(), tree->end(), [&](const auto &device) { return name.empty() || lowered(device.instance) == lowered(name); });
		if (found == tree->end()) {
			call.ret(no_such_node);
			return;
		}
		call.store<uint32_t>(call[0], nodes->number_of(found->instance));
		call.ret(success);
	});
	registry.add("CM_Get_Device_ID" + end, 4 + more, [nodes, wide](ApiCall &call) {
		const auto tree = nodes->devices();
		const auto *device = nodes->find(*tree, call.u32(0));
		call.ret(device ? give_text(call, device->instance + u'\0', wide, call[1], call.u32(2)) : no_such_node);
	});
	registry.add("CM_Get_DevNode_Registry_Property" + end, 6 + more, [nodes, wide](ApiCall &call) {
		const auto tree = nodes->devices();
		const auto *device = nodes->find(*tree, call.u32(0));
		const auto value = device ? common_property(*device, call.u32(1) + 1) : std::nullopt;
		if (!device || !value || !call[4]) {
			call.ret(!device ? no_such_node : !value ? no_such_value : invalid_pointer);
			return;
		}
		// The types and the forms of the registry: the class is text there.
		auto bytes = value->bytes;
		uint32_t type = value->type == text ? 1 : value->type == texts ? 7 : value->type == whole_number ? 4 : 3;
		if (call.u32(1) == 9)
			bytes = text_value(guid_text(device->setup->guid)).bytes, type = 1;
		if (!wide && (type == 1 || type == 7))
			bytes = characters({reinterpret_cast<const char16_t *>(bytes.data()), bytes.size() / 2}, false);
		if (call[2])
			call.store<uint32_t>(call[2], type);
		call.ret(give(call, bytes, call[3], call[4]));
	});
}

// The names of the devices a filter lets through, each with its end.
std::optional<std::u16string> device_names(const std::vector<HostDevice> &tree, std::u16string filter, uint32_t flags)
{
	std::vector<std::u16string> names;
	filter = lowered(filter);
	// By the start of the name or by the class; the other filters are about relations no device here has.
	if (flags & 0xfe)
		return std::u16string();
	for (size_t index = 0; index < tree.size(); ++index) {
		const auto name = lowered(tree[index].instance);
		if (flags & 0x200 ? guid_text(tree[index].setup->guid) != filter : flags & 1 && !name.starts_with(filter + u"\\"))
			continue;
		names.push_back(tree[index].instance);
	}
	return joined(names);
}

std::u16string interface_names(const std::vector<HostDevice> &tree, const Guid &guid, const std::u16string &instance)
{
	std::vector<std::u16string> names;
	for (const auto &device : tree)
		if (instance.empty() || lowered(device.instance) == lowered(instance))
			for (const auto &item : device.interfaces)
				if (item.guid == guid)
					names.push_back(item.path);
	return joined(names);
}

void register_lists(ApiRegistry &registry, const Nodes &nodes, const std::string &end, uint32_t more, bool wide)
{
	const auto name_at = [wide](ApiCall &call, uint64_t address) { return !address ? std::u16string() : wide ? call.wide(address, 256) : from_utf8(call.narrow(address, 256)); };
	// A list ends with an empty text, and an empty one is that alone.
	registry.add("CM_Get_Device_ID_List" + end, 4 + more, [=](ApiCall &call) {
		call.ret(give_text(call, *device_names(*nodes->devices(), name_at(call, call[0]), call.u32(3)) + u'\0', wide, call[1], call.u32(2)));
	});
	registry.add("CM_Get_Device_ID_List_Size" + end, 3 + more, [=](ApiCall &call) {
		if (!call[0]) {
			call.ret(invalid_pointer);
			return;
		}
		call.store<uint32_t>(call[0], uint32_t(device_names(*nodes->devices(), name_at(call, call[1]), call.u32(2))->size() + 1));
		call.ret(success);
	});
	registry.add("CM_Get_Device_Interface_List" + end, 5 + more, [=](ApiCall &call) {
		if (!call[0] || !call[2] || !call.u32(3)) {
			call.ret(invalid_pointer);
			return;
		}
		call.ret(give_text(call, interface_names(*nodes->devices(), guid_at(call, call[0]), name_at(call, call[1])) + u'\0', wide, call[2], call.u32(3)));
	});
	registry.add("CM_Get_Device_Interface_List_Size" + end, 4 + more, [=](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.ret(invalid_pointer);
			return;
		}
		call.store<uint32_t>(call[0], uint32_t(interface_names(*nodes->devices(), guid_at(call, call[1]), name_at(call, call[2])).size() + 1));
		call.ret(success);
	});
}

void register_relations(ApiRegistry &registry, const Nodes &nodes, const std::string &end, uint32_t more)
{
	// All devices are children of the root.
	registry.add("CM_Get_Parent" + end, 3 + more, [nodes](ApiCall &call) {
		const auto tree = nodes->devices();
		const auto *device = nodes->find(*tree, call.u32(1));
		if (!device || device == &tree->front() || !call[0]) {
			call.ret(call[0] ? no_such_node : invalid_pointer);
			return;
		}
		call.store<uint32_t>(call[0], nodes->number_of(tree->front().instance));
		call.ret(success);
	});
	for (const bool child : {true, false})
		registry.add((child ? "CM_Get_Child" : "CM_Get_Sibling") + end, 3 + more, [nodes, child](ApiCall &call) {
			const auto tree = nodes->devices();
			const auto *device = nodes->find(*tree, call.u32(1));
			const size_t place = device ? size_t(device - tree->data()) : 0;
			if (!call[0] || !device || child != (place == 0) || place + 1 >= tree->size()) {
				call.ret(call[0] ? no_such_node : invalid_pointer);
				return;
			}
			call.store<uint32_t>(call[0], nodes->number_of((*tree)[place + 1].instance));
			call.ret(success);
		});
	registry.add("CM_Get_Depth" + end, 3 + more, [nodes](ApiCall &call) {
		const auto tree = nodes->devices();
		const auto *device = nodes->find(*tree, call.u32(1));
		if (device && call[0])
			call.store<uint32_t>(call[0], device == &tree->front() ? 0 : 1);
		call.ret(!call[0] ? invalid_pointer : device ? success : no_such_node);
	});
	registry.add("CM_Get_Device_ID_Size" + end, 3 + more, [nodes](ApiCall &call) {
		const auto tree = nodes->devices();
		const auto *device = nodes->find(*tree, call.u32(1));
		if (call[0])
			call.store<uint32_t>(call[0], device ? uint32_t(device->instance.size()) : 0);
		call.ret(!call[0] ? invalid_pointer : device ? success : no_such_node);
	});
	registry.add("CM_Get_DevNode_Status" + end, 4 + more, [nodes](ApiCall &call) {
		const auto tree = nodes->devices();
		if (!call[0] || !call[1] || !nodes->find(*tree, call.u32(2))) {
			call.ret(call[0] && call[1] ? no_such_node : invalid_pointer);
			return;
		}
		// Its driver is loaded, and it is started.
		call.store<uint32_t>(call[0], 0x0180200a);
		call.store<uint32_t>(call[1], 0);
		call.ret(success);
	});
}

void register_properties(ApiRegistry &registry, const Nodes &nodes, const std::string &end, uint32_t more)
{
	registry.add("CM_Get_DevNode_Property" + (end.empty() ? "W" : end + "W"), 6 + more, [nodes](ApiCall &call) {
		if (!call[1] || !call[2] || !call[4]) {
			call.ret(invalid_pointer);
			return;
		}
		const auto tree = nodes->devices();
		const auto *device = nodes->find(*tree, call.u32(0));
		const auto value = device ? device_property(*tree, *device, guid_at(call, call[1]), call.load<uint32_t>(call[1] + 16)) : std::nullopt;
		call.store<uint32_t>(call[2], value ? value->type : 0);
		if (!value)
			call.store<uint32_t>(call[4], 0);
		call.ret(!device ? no_such_node : value ? give(call, value->bytes, call[3], call[4]) : no_such_value);
	});
	registry.add("CM_Get_DevNode_Property_Keys" + end, 4 + more, [nodes](ApiCall &call) {
		const auto tree = nodes->devices();
		const auto *device = nodes->find(*tree, call.u32(0));
		if (!device || !call[2]) {
			call.ret(call[2] ? no_such_node : invalid_pointer);
			return;
		}
		const auto keys = property_keys(*tree, *device);
		const auto room = call.load<uint32_t>(call[2]);
		call.store<uint32_t>(call[2], uint32_t(keys.size()));
		for (size_t index = 0; call[1] && room >= keys.size() && index < keys.size(); ++index) {
			call.write(call[1] + index * 20, keys[index].first);
			call.store<uint32_t>(call[1] + index * 20 + 16, keys[index].second);
		}
		call.ret(call[1] && room >= keys.size() ? success : buffer_small);
	});
	// What an interface says of itself: its class, that it is there, and the device it belongs to.
	registry.add("CM_Get_Device_Interface_Property" + (end.empty() ? "W" : end + "W"), 6 + more, [nodes](ApiCall &call) {
		if (!call[0] || !call[1] || !call[2] || !call[4]) {
			call.ret(invalid_pointer);
			return;
		}
		const auto path = lowered(call.wide(call[0], 1024));
		const auto group = guid_at(call, call[1]);
		const auto property = call.load<uint32_t>(call[1] + 16);
		const auto tree = nodes->devices();
		std::optional<DeviceValue> value;
		bool known = false;
		for (const auto &device : *tree)
			for (const auto &item : device.interfaces)
				if (lowered(item.path) == path) {
					known = true;
					if (group == identity_group && property == 256)
						value = text_value(device.instance);
					else if (group == interface_group && property == 2)
						value = text_value(device.name.empty() ? device.description : device.name);
					else if (group == interface_group && property == 3)
						value = DeviceValue{byte_boolean, {0xff}};
					else if (group == interface_group && property == 4)
						value = guid_value(item.guid);
				}
		call.store<uint32_t>(call[2], value ? value->type : 0);
		if (!value)
			call.store<uint32_t>(call[4], 0);
		call.ret(!known ? no_such_interface : value ? give(call, value->bytes, call[3], call[4]) : no_such_value);
	});
}

}

void register_device_tree_api(ApiRegistry &registry)
{
	const auto nodes = std::make_shared<DeviceNodes>();
	// The Ex forms name a computer in their last argument, which can only be this one.
	for (const bool extended : {false, true}) {
		const std::string end = extended ? "_Ex" : "";
		register_relations(registry, nodes, end, extended);
		register_properties(registry, nodes, end, extended);
		for (const bool wide : {false, true}) {
			register_nodes(registry, nodes, end + (wide ? "W" : "A"), extended, wide);
			register_lists(registry, nodes, end + (wide ? "W" : "A"), extended, wide);
		}
	}
}

}
