#include "device_nodes.h"
#include "registry.h"

#include <array>
#include <set>

// cfgmgr32.dll beside the tree of devices: the classes, their keys and the devices' own, the profile of the hardware, and the requests of
// a change. The devices are the host's: a program may look at them, and what would change them is refused as to one without the rights.

namespace raven {

namespace {

constexpr uint32_t remove_vetoed = 0x17, invalid_data = 0x1f, no_more_profiles = 0x23, no_such_key = 0x2e, no_services = 0x34, access_denied = 0x33;

constexpr uint64_t local_machine = 0x80000002ULL;
constexpr std::u16string_view class_root = u"SYSTEM\\CurrentControlSet\\Control\\Class", interface_root = u"SYSTEM\\CurrentControlSet\\Control\\DeviceClasses";
constexpr Guid class_group{0xfc, 0xbf, 0x9a, 0x25, 0xa7, 0x50, 0xce, 0x47, 0xaf, 0x08, 0x68, 0xc9, 0xa7, 0xd7, 0x33, 0x66};
constexpr Guid name_group{0x30, 0xf1, 0x25, 0xb7, 0xef, 0x47, 0x1a, 0x10, 0xa5, 0xf1, 0x02, 0x60, 0x8c, 0x9e, 0xeb, 0xac};
constexpr uint32_t text_type = 0x12;

std::u16string text_at(ApiCall &call, uint64_t address, bool wide)
{
	return !address ? std::u16string() : wide ? call.wide(address, 1024) : from_utf8(call.narrow(address, 1024));
}

// Gives a text to a buffer whose size, in characters and with the zero, is behind a pointer.
uint32_t give_sized(ApiCall &call, std::u16string text, bool wide, uint64_t buffer, uint64_t size)
{
	text += u'\0';
	const auto bytes = characters(text, wide);
	const auto count = uint32_t(bytes.size() / (wide ? 2 : 1)), room = call.load<uint32_t>(size);
	call.store<uint32_t>(size, count);
	if (!buffer || room < count)
		return buffer_small;
	call.write(buffer, bytes);
	return success;
}

uint32_t give_bytes(ApiCall &call, std::span<const uint8_t> bytes, uint64_t buffer, uint64_t size)
{
	const auto room = call.load<uint32_t>(size);
	call.store<uint32_t>(size, uint32_t(bytes.size()));
	if (!buffer || room < bytes.size())
		return buffer_small;
	call.write(buffer, bytes);
	return success;
}

// "PCI\VEN_8086&DEV_A7A0\3&11583659": the bus, the device and which one of them.
bool names_device(std::u16string_view name)
{
	const auto first = name.find(u'\\');
	const auto second = first == name.npos ? name.npos : name.find(u'\\', first + 1);
	return second != name.npos && first && second > first + 1 && second + 1 < name.size() && name.find(u'\\', second + 1) == name.npos;
}

// A key opened for a program, or made when it may be: 0 makes what is not there and 1 does not.
uint32_t open_key(ApiCall &call, NativeRegistry &hive, const std::u16string &path, uint32_t how, uint64_t out)
{
	uint64_t key = 0;
	uint32_t disposition = 0;
	const auto status = how ? hive.open(local_machine, path, key) : hive.create(local_machine, path, key, disposition);
	call.store_pointer(out, status ? 0 : key);
	return status ? no_such_key : success;
}

void register_machine(ApiRegistry &registry, const std::string &end, uint32_t more)
{
	registry.add("CM_Get_Version" + end, more, [](ApiCall &call) { call.ret(0x400); });
	registry.add("CM_Is_Version_Available" + end, 1 + more, [](ApiCall &call) { call.ret(1); });
	// The configuration manager is there, with its services.
	registry.add("CM_Get_Global_State" + end, 2 + more, [](ApiCall &call) {
		if (call[0] && !call.u32(1))
			call.store<uint32_t>(call[0], 5);
		call.ret(!call[0] ? invalid_pointer : call.u32(1) ? invalid_flag : success);
	});
	registry.add("CM_Is_Dock_Station_Present" + end, 1 + more, [](ApiCall &call) {
		if (call[0])
			call.store<uint32_t>(call[0], 0);
		call.ret(call[0] ? success : invalid_pointer);
	});
	registry.add("CM_Request_Eject_PC" + end, more, [](ApiCall &call) { call.ret(no_such_node); });
	registry.add("CM_Run_Detection" + end, 1 + more, [](ApiCall &call) { call.ret(no_services); });
	registry.add("CM_Set_HW_Prof" + end, 2 + more, [](ApiCall &call) { call.ret(no_services); });
	for (const bool wide : {false, true}) {
		const std::string name = end + (wide ? "W" : "A");
		// The one profile there is, by its place or as the current one: its number, its name of 80 characters and what is known of the dock.
		registry.add("CM_Get_Hardware_Profile_Info" + name, 3 + more, [wide](ApiCall &call) {
			if (!call[1] || call.u32(2)) {
				call.ret(call[1] ? invalid_flag : invalid_pointer);
				return;
			}
			const auto text = characters(u"Undocked Profile", wide);
			std::vector<uint8_t> about(8 + 80 * (wide ? 2 : 1));
			if (call.u32(0) && call.u32(0) != ~0U) {
				call.write(call[1], about);
				call.ret(no_more_profiles);
				return;
			}
			about[0] = 1;
			std::copy(text.begin(), text.end(), about.begin() + 4);
			call.write(call[1], about);
			call.ret(success);
		});
		for (const bool set : {false, true})
			registry.add((set ? "CM_Set_HW_Prof_Flags" : "CM_Get_HW_Prof_Flags") + name, 4 + more, [wide, set](ApiCall &call) {
				if (!call[0] || (!set && !call[2])) {
					call.ret(invalid_pointer);
					return;
				}
				if (!names_device(text_at(call, call[0], wide))) {
					call.ret(invalid_identifier);
					return;
				}
				if (!set)
					call.store<uint32_t>(call[2], 0);
				call.ret(success);
			});
	}
}

const SetupClass *class_at(ApiCall &call, uint64_t address) { return address ? find_setup_class(guid_at(call, address)) : nullptr; }

std::optional<std::u16string> class_text(const SetupClass &setup, const Guid &group, uint32_t property)
{
	if ((group == class_group && property == 2) || (group == name_group && property == 10))
		return setup.label;
	return group == class_group && property == 3 ? std::optional(setup.name) : std::nullopt;
}

void register_classes(ApiRegistry &registry, NativeRegistry &hive, const Nodes &nodes, const std::string &end, uint32_t more)
{
	registry.add("CM_Enumerate_Classes" + end, 3 + more, [](ApiCall &call) {
		if (!call[1] || call.u32(2) & ~1U) {
			call.ret(call[1] ? invalid_flag : invalid_pointer);
			return;
		}
		static constexpr std::array interfaces{hid_interface, display_interface, disk_interface};
		const auto &classes = setup_classes();
		const bool of_interfaces = call.u32(2) & 1;
		const size_t index = call.u32(0);
		if (index >= (of_interfaces ? interfaces.size() : classes.size())) {
			call.ret(no_such_value);
			return;
		}
		call.write(call[1], of_interfaces ? interfaces[index] : classes[index].guid);
		call.ret(success);
	});
	registry.add("CM_Delete_Class_Key" + end, 2 + more, [](ApiCall &call) {
		call.ret(!call[0] ? invalid_pointer : class_at(call, call[0]) ? access_denied : no_such_key);
	});
	registry.add("CM_Get_Class_Property_Keys" + end, 4 + more, [](ApiCall &call) {
		if (!call[0] || !call[2]) {
			call.ret(invalid_pointer);
			return;
		}
		static constexpr std::array<std::pair<Guid, uint32_t>, 3> keys{{{name_group, 10}, {class_group, 2}, {class_group, 3}}};
		const bool known = class_at(call, call[0]);
		const auto room = call.load<uint32_t>(call[2]);
		call.store<uint32_t>(call[2], known ? uint32_t(keys.size()) : 0);
		if (!known || !call[1] || room < keys.size()) {
			call.ret(known ? buffer_small : no_such_key);
			return;
		}
		for (size_t index = 0; index < keys.size(); ++index) {
			call.write(call[1] + index * 20, keys[index].first);
			call.store<uint32_t>(call[1] + index * 20 + 16, keys[index].second);
		}
		call.ret(success);
	});
	registry.add("CM_Get_Class_Property" + (end.empty() ? "W" : end + "W"), 6 + more, [](ApiCall &call) {
		if (!call[0] || !call[1] || !call[2] || !call[4]) {
			call.ret(invalid_pointer);
			return;
		}
		const auto *setup = class_at(call, call[0]);
		const auto text = setup ? class_text(*setup, guid_at(call, call[1]), call.load<uint32_t>(call[1] + 16)) : std::nullopt;
		if (!text) {
			call.store<uint32_t>(call[4], 0);
			call.ret(setup ? no_such_value : no_such_key);
			return;
		}
		call.store<uint32_t>(call[2], text_type);
		call.ret(give_bytes(call, characters(*text + u'\0', true), call[3], call[4]));
	});
	registry.add("CM_Set_Class_Property" + (end.empty() ? "W" : end + "W"), 6 + more, [](ApiCall &call) {
		call.ret(!call[0] || !call[1] ? invalid_pointer : class_at(call, call[0]) ? access_denied : no_such_key);
	});
	for (const bool wide : {false, true}) {
		const std::string name = end + (wide ? "W" : "A");
		registry.add("CM_Get_Class_Name" + name, 4 + more, [wide](ApiCall &call) {
			const auto *setup = class_at(call, call[0]);
			call.ret(!call[0] || !call[2] ? invalid_pointer : setup ? give_sized(call, setup->name, wide, call[1], call[2]) : no_such_key);
		});
		registry.add("CM_Get_Class_Key_Name" + name, 4 + more, [wide](ApiCall &call) {
			call.ret(!call[0] || !call[2] ? invalid_pointer : give_sized(call, guid_text(guid_at(call, call[0])), wide, call[1], call[2]));
		});
		registry.add("CM_Open_Class_Key" + name, 6 + more, [&hive](ApiCall &call) {
			if (!call[4] || call.u32(3) > 1 || call.u32(5) > 1) {
				if (call[4])
					call.store_pointer(call[4], 0);
				call.ret(!call[4] ? invalid_pointer : call.u32(3) > 1 ? invalid_data : invalid_flag);
				return;
			}
			std::u16string path(call.u32(5) ? interface_root : class_root);
			if (call[0])
				path += u"\\" + guid_text(guid_at(call, call[0]));
			call.ret(open_key(call, hive, path, call.u32(3), call[4]));
		});
		// The buses Windows knows of, whether something is on them or not, and those of the devices.
		registry.add("CM_Enumerate_Enumerators" + name, 4 + more, [nodes, wide](ApiCall &call) {
			if (!call[1] || !call[2]) {
				call.ret(invalid_pointer);
				return;
			}
			std::vector<std::u16string> buses{u"ACPI", u"DISPLAY", u"HID", u"HTREE", u"PCI", u"ROOT", u"SCSI", u"STORAGE", u"SW", u"SWD", u"USB"};
			for (const auto &device : *nodes->devices())
				if (const auto bus = device.instance.substr(0, device.instance.find(u'\\')); std::find(buses.begin(), buses.end(), bus) == buses.end())
					buses.push_back(bus);
			call.ret(call.u32(0) < buses.size() ? give_sized(call, buses[call.u32(0)], wide, call[1], call[2]) : no_such_value);
		});
	}
}

// Who may open the devices of a class, and what kind of device they are. Only display adapters have something of their own here.
void register_class_values(ApiRegistry &registry)
{
	for (const bool wide : {false, true}) {
		const std::string name = wide ? "W" : "A";
		registry.add("CM_Get_Class_Registry_Property" + name, 7, [wide](ApiCall &call) {
			if (!call[0] || !call[4]) {
				call.ret(invalid_pointer);
				return;
			}
			const auto *setup = class_at(call, call[0]);
			// The system alone, as a descriptor and as "D:P(A;;GA;;;SY)".
			static constexpr uint8_t system_only[]{1, 0, 4, 0x90, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 20, 0, 0, 0, 2, 0, 28, 0, 1, 0, 0, 0, 0, 0, 20, 0, 0, 0, 0, 0x10,
				1, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0};
			const uint32_t property = call.u32(1);
			std::vector<uint8_t> bytes;
			uint32_t type = 4;
			if (setup && setup->name == u"Display") {
				if (property == 0x18)
					type = 3, bytes.assign(std::begin(system_only), std::end(system_only));
				else if (property == 0x19)
					type = 1, bytes = characters(std::u16string_view(u"D:P(A;;GA;;;SY)\0", 16), wide);
				else if (property == 0x1a)
					bytes = {0x23, 0, 0, 0};
				else if (property == 0x1c)
					bytes = {0, 1, 0, 0};
			}
			if (bytes.empty()) {
				call.store<uint32_t>(call[4], 0);
				call.ret(setup ? no_such_value : no_such_key);
				return;
			}
			if (call[2])
				call.store<uint32_t>(call[2], type);
			call.ret(give_bytes(call, bytes, call[3], call[4]));
		});
		registry.add("CM_Set_Class_Registry_Property" + name, 6, [](ApiCall &call) {
			call.ret(!call[0] ? invalid_pointer : class_at(call, call[0]) ? access_denied : no_such_key);
		});
	}
}

struct FoundInterface {
	const HostDevice *device = nullptr;
	const DeviceInterface *item = nullptr;
};

// A path is one of an interface only with the class at its end, "\\?\HID#...#{4d1e55b2-...}".
std::pair<FoundInterface, uint32_t> interface_of(const std::vector<HostDevice> &tree, const std::u16string &path)
{
	const auto wanted = lowered(path);
	for (const auto &device : tree)
		for (const auto &item : device.interfaces)
			if (lowered(item.path) == wanted)
				return {{&device, &item}, success};
	return {{}, wanted.starts_with(u"\\\\?\\") && wanted.find(u"#{") != wanted.npos ? no_such_interface : invalid_data};
}

void register_interfaces(ApiRegistry &registry, NativeRegistry &hive, const Nodes &nodes, const std::string &end, uint32_t more)
{
	registry.add("CM_Get_Device_Interface_Property_Keys" + end + "W", 4 + more, [nodes](ApiCall &call) {
		if (!call[0] || !call[2]) {
			call.ret(invalid_pointer);
			return;
		}
		static constexpr Guid identity_group{0xc8, 0x4f, 0xc3, 0x78, 0x4a, 0x10, 0xca, 0x4a, 0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57};
		static constexpr Guid interface_group{0x6e, 0x51, 0x6e, 0x02, 0x14, 0xb8, 0x4b, 0x41, 0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22};
		static constexpr std::array<std::pair<Guid, uint32_t>, 4> keys{{{identity_group, 256}, {interface_group, 2}, {interface_group, 3}, {interface_group, 4}}};
		const auto tree = nodes->devices();
		const auto [found, status] = interface_of(*tree, call.wide(call[0], 1024));
		const auto room = call.load<uint32_t>(call[2]);
		call.store<uint32_t>(call[2], status ? 0 : uint32_t(keys.size()));
		if (status || !call[1] || room < keys.size()) {
			call.ret(status ? status : uint32_t(buffer_small));
			return;
		}
		for (size_t index = 0; index < keys.size(); ++index) {
			call.write(call[1] + index * 20, keys[index].first);
			call.store<uint32_t>(call[1] + index * 20 + 16, keys[index].second);
		}
		call.ret(success);
	});
	registry.add("CM_Set_Device_Interface_Property" + end + "W", 6 + more, [nodes](ApiCall &call) {
		const auto tree = nodes->devices();
		const auto status = call[0] ? interface_of(*tree, call.wide(call[0], 1024)).second : uint32_t(invalid_pointer);
		call.ret(status ? status : uint32_t(access_denied));
	});
	for (const bool wide : {false, true}) {
		const std::string name = end + (wide ? "W" : "A");
		// The path under which the same device is there for another class.
		registry.add("CM_Get_Device_Interface_Alias" + name, 5 + more, [nodes, wide](ApiCall &call) {
			if (!call[0] || !call[1] || !call[3]) {
				call.ret(invalid_pointer);
				return;
			}
			const auto tree = nodes->devices();
			const auto [found, status] = interface_of(*tree, text_at(call, call[0], wide));
			const auto wanted = guid_at(call, call[1]);
			if (!status)
				for (const auto &item : found.device->interfaces)
					if (item.guid == wanted) {
						call.ret(give_sized(call, item.path, wide, call[2], call[3]));
						return;
					}
			call.ret(status ? status : uint32_t(no_such_interface));
		});
		registry.add("CM_Open_Device_Interface_Key" + name, 5 + more, [&hive, nodes, wide](ApiCall &call) {
			if (!call[0] || !call[3]) {
				call.ret(invalid_pointer);
				return;
			}
			const auto tree = nodes->devices();
			auto path = text_at(call, call[0], wide);
			if (const auto status = interface_of(*tree, path).second) {
				call.ret(status);
				return;
			}
			const auto group = guid_text(interface_of(*tree, path).first.item->guid);
			std::replace(path.begin(), path.end(), u'\\', u'#');
			call.ret(open_key(call, hive, std::u16string(interface_root) + u"\\" + group + u"\\" + path + u"\\#\\Device Parameters", call.u32(2), call[3]));
		});
		for (const bool whole : {false, true})
			registry.add((whole ? "CM_Unregister_Device_Interface" : "CM_Delete_Device_Interface_Key") + name, 2 + more, [nodes, wide, whole](ApiCall &call) {
				const auto tree = nodes->devices();
				const auto status = call[0] ? interface_of(*tree, text_at(call, call[0], wide)).second : uint32_t(invalid_pointer);
				call.ret(!status ? uint32_t(access_denied) : whole && status == invalid_data ? uint32_t(no_such_interface) : status);
			});
		registry.add("CM_Register_Device_Interface" + name, 6 + more, [nodes](ApiCall &call) {
			call.ret(!nodes->find(*nodes->devices(), call.u32(0)) ? invalid_node : call[1] && call[4] ? access_denied : invalid_pointer);
		});
	}
}

void register_device_keys(ApiRegistry &registry, NativeRegistry &hive, const Nodes &nodes, const std::string &end, uint32_t more)
{
	registry.add("CM_Open_DevNode_Key" + end, 6 + more, [&hive, nodes](ApiCall &call) {
		constexpr uint32_t software = 1, user = 0x100, configuration = 0x200;
		const uint32_t kind = call.u32(5);
		if (!call[4] || kind & ~(software | user | configuration)) {
			call.ret(call[4] ? invalid_flag : invalid_pointer);
			return;
		}
		const auto tree = nodes->devices();
		const auto *device = nodes->find(*tree, call.u32(0));
		if (!device || device == &tree->front() || (kind & software && device->driver.empty())) {
			call.store_pointer(call[4], 0);
			call.ret(device ? no_such_key : invalid_node);
			return;
		}
		// What belongs to the driver lies with its class, and what belongs to the device with its name.
		const auto path = kind & software ? std::u16string(class_root) + u"\\" + device->driver
			: u"SYSTEM\\CurrentControlSet\\Enum\\" + device->instance + u"\\Device Parameters";
		call.ret(open_key(call, hive, path, call.u32(3), call[4]));
	});
	registry.add("CM_Delete_DevNode_Key" + end, 3 + more, [nodes](ApiCall &call) {
		const auto tree = nodes->devices();
		const auto *device = nodes->find(*tree, call.u32(0));
		call.ret(!device ? invalid_node : device == &tree->front() ? success : access_denied);
	});
	for (const bool wide : {false, true})
		registry.add("CM_Get_DevNode_Custom_Property" + end + (wide ? "W" : "A"), 6 + more, [nodes](ApiCall &call) {
			const bool known = nodes->find(*nodes->devices(), call.u32(0));
			if (known && call[1] && call[4])
				call.store<uint32_t>(call[4], 0);
			call.ret(!known ? invalid_node : call[1] && call[4] ? no_such_value : invalid_pointer);
		});
}

void register_changes(ApiRegistry &registry, const Nodes &nodes, const std::string &end, uint32_t more)
{
	// Each request, with its words, which of them is the device, and the answers for the root and for the others.
	struct Request {
		std::string name;
		uint32_t words, device, root, other;
	};
	const Request requests[] = {{"CM_Disable_DevNode" + end, 2, 0, failure, access_denied}, {"CM_Enable_DevNode" + end, 2, 0, invalid_node, success},
		{"CM_Setup_DevNode" + end, 2, 0, success, success}, {"CM_Uninstall_DevNode" + end, 2, 0, access_denied, access_denied},
		{"CM_Set_DevNode_Problem" + end, 3, 0, access_denied, access_denied}, {"CM_Register_Device_Driver" + end, 2, 0, access_denied, access_denied},
		{"CM_Set_DevNode_Registry_Property" + end + "A", 5, 0, access_denied, access_denied},
		{"CM_Set_DevNode_Registry_Property" + end + "W", 5, 0, access_denied, access_denied},
		{"CM_Set_DevNode_Property" + end + "W", 6, 0, access_denied, access_denied}, {"CM_Add_ID" + end + "A", 3, 0, access_denied, access_denied},
		{"CM_Add_ID" + end + "W", 3, 0, access_denied, access_denied}, {"CM_Install_DevNode" + end + "W", 8, 0, access_denied, access_denied}};
	for (const auto &request : requests)
		registry.add(request.name, request.words + more, [nodes, root = request.root, other = request.other](ApiCall &call) {
			const auto tree = nodes->devices();
			const auto *device = nodes->find(*tree, call.u32(0));
			call.ret(!device ? uint32_t(invalid_node) : device == &tree->front() ? root : other);
		});
	registry.add("CM_Reenumerate_DevNode" + end, 2 + more, [nodes](ApiCall &call) {
		call.ret(!nodes->find(*nodes->devices(), call.u32(0)) ? invalid_node : call.u32(1) & ~7U ? invalid_flag : success);
	});
	for (const auto &[name, words] : {std::pair("CM_Remove_SubTree", 2U), std::pair("CM_Query_Remove_SubTree", 2U), std::pair("CM_Move_DevNode", 3U)})
		registry.add(name + end, words + more, [](ApiCall &call) { call.ret(no_services); });
	for (const bool wide : {false, true}) {
		const std::string name = end + (wide ? "W" : "A");
		// Taking a device away is vetoed, for the reason that the program has not the rights: 12 of PNP_VETO_TYPE.
		for (const char *start : {"CM_Query_And_Remove_SubTree", "CM_Request_Device_Eject"})
			registry.add(start + name, 5 + more, [nodes, wide](ApiCall &call) {
				const auto tree = nodes->devices();
				const auto *device = nodes->find(*tree, call.u32(0));
				if (!device) {
					call.ret(invalid_node);
					return;
				}
				const bool root = device == &tree->front();
				if (call[1])
					call.store<uint32_t>(call[1], root ? 0 : 12);
				if (call[2] && call.u32(3)) {
					auto text = root ? std::u16string() : device->instance;
					text.resize(std::min<size_t>(text.size(), call.u32(3) - 1));
					call.write(call[2], characters(text + u'\0', wide));
				}
				call.ret(root ? failure : remove_vetoed);
			});
		registry.add("CM_Create_DevNode" + name, 4 + more, [wide](ApiCall &call) {
			call.ret(!call[0] || !call[1] ? invalid_pointer : names_device(text_at(call, call[1], wide)) ? access_denied : invalid_identifier);
		});
	}
}

// Notices of interfaces and devices that come and go. They are taken, and none is ever sent.
void register_notices(ApiRegistry &registry)
{
	struct Notices {
		std::mutex guard;
		std::set<uint64_t> known;
		uint64_t last = 0x100;
	};
	const auto notices = std::make_shared<Notices>();
	registry.add("CM_Register_Notification", 4, [notices](ApiCall &call) {
		constexpr uint32_t filter_size = 416, about_interface = 0, about_handle = 1, about_device = 2;
		if (!call[0] || !call[2] || call.load<uint32_t>(call[0]) != filter_size) {
			call.ret(invalid_data);
			return;
		}
		const auto kind = call.load<uint32_t>(call[0] + 8);
		if (kind != about_interface && kind != about_handle && kind != about_device) {
			call.ret(invalid_data);
			return;
		}
		const bool every = call.load<uint32_t>(call[0] + 4) != 0;
		if (!call[3] || (kind == about_device && !every && !call.load<uint16_t>(call[0] + 16))) {
			call.ret(failure);
			return;
		}
		const std::lock_guard hold(notices->guard);
		notices->known.insert(notices->last += 0x10);
		call.store_pointer(call[3], notices->last);
		call.ret(success);
	});
	registry.add("CM_Unregister_Notification", 1, [notices](ApiCall &call) {
		const std::lock_guard hold(notices->guard);
		call.ret(notices->known.erase(call[0]) ? success : invalid_data);
	});
}

// The codes as Windows errors, and as those of the setup API.
void register_codes(ApiRegistry &registry)
{
	static constexpr std::pair<uint32_t, uint32_t> windows_errors[]{{0, 0}, {2, 8}, {3, 1784}, {4, 1004}, {5, 13}, {0xd, 1168}, {0x10, 183}, {0x1a, 122}, {0x1c, 6},
		{0x1d, 1015}, {0x1e, 13}, {0x25, 1168}, {0x2e, 2}, {0x2f, 13}, {0x30, 1062}, {0x31, 1062}, {0x32, 1062}, {0x33, 5}, {0x34, 120}, {0x35, 13}, {0x37, 1168}, {0x38, 13}};
	static constexpr std::pair<uint32_t, uint32_t> setup_errors[]{{0, 0}, {2, 8}, {3, 1784}, {4, 1004}, {5, 0xe000020b}, {0xd, 0xe000020b}, {0x10, 0xe0000207}, {0x1a, 122},
		{0x1c, 6}, {0x1d, 0xe000023a}, {0x1e, 0xe0000205}, {0x25, 1168}, {0x28, 0xe0000231}, {0x2e, 0xe0000204}, {0x2f, 0xe0000220}, {0x30, 0xe0000221}, {0x31, 0xe0000222},
		{0x32, 0xe0000223}, {0x33, 5}, {0x34, 120}, {0x35, 0xe0000209}, {0x37, 0xe0000225}, {0x38, 0xe000021f}};
	const auto add = [&registry](const char *name, std::span<const std::pair<uint32_t, uint32_t>> table) {
		registry.add(name, 2, [table](ApiCall &call) {
			const auto found = std::find_if(table.begin(), table.end(), [&](const auto &entry) { return entry.first == call.u32(0); });
			call.ret(found == table.end() ? call.u32(1) : found->second);
		});
	};
	add("CM_MapCrToWin32Err", windows_errors);
	add("CM_MapCrToSpErr", setup_errors);
}

}

void register_device_settings_api(ApiRegistry &registry, NativeRegistry &hive, const Nodes &nodes)
{
	for (const bool extended : {false, true}) {
		const std::string end = extended ? "_Ex" : "";
		register_machine(registry, end, extended);
		register_classes(registry, hive, nodes, end, extended);
		register_interfaces(registry, hive, nodes, end, extended);
		register_device_keys(registry, hive, nodes, end, extended);
		register_changes(registry, nodes, end, extended);
	}
	register_class_values(registry);
	register_notices(registry);
	register_codes(registry);
	// Another machine cannot be reached; without a name it is this one.
	for (const bool wide : {false, true})
		registry.add(wide ? "CM_Connect_MachineW" : "CM_Connect_MachineA", 2, [wide](ApiCall &call) {
			if (!call[1]) {
				call.ret(invalid_pointer);
				return;
			}
			const bool here = text_at(call, call[0], wide).empty();
			call.store_pointer(call[1], here ? 0x10 : 0);
			call.ret(here ? success : no_services);
		});
	registry.add("CM_Disconnect_Machine", 1, [](ApiCall &call) { call.ret(call[0] ? success : invalid_pointer); });
	registry.add("CMP_Init_Detection", 1, [](ApiCall &call) { call.ret(invalid_data); });
	registry.add("CMP_Report_LogOn", 2, [](ApiCall &call) { call.ret(invalid_data); });
	registry.add("CMP_GetBlockedDriverInfo", 4, [](ApiCall &call) { call.ret(no_services); });
	// Nothing is being installed, and the services are there.
	registry.add("CMP_WaitNoPendingInstallEvents", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("CMP_WaitServicesAvailable", 1, [](ApiCall &call) { call.ret(success); });
}

}
