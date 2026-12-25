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
