#include "record_block.h"
#include "text.h"

#include <algorithm>

// What programs ask of the computer's settings in passing: its power plan, the folders of its profiles, the user its network connections
// are made as and the cipher suites it prefers.

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_access_denied = 5, error_out_of_memory = 8, error_invalid_parameter = 87, error_insufficient_buffer = 122,
	error_more_data = 234, error_not_connected = 2250;

uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	auto inner = call.with(std::move(arguments));
	registry.find(name)->second(inner);
	return inner.result;
}

void register_power_plan(ApiRegistry &registry, KernelContext &context)
{
	// GUID_TYPICAL_POWER_SAVINGS, the plan Windows starts with.
	static const std::vector<uint8_t> balanced = {0x22, 0x42, 0x1b, 0x38, 0x94, 0xf6, 0xf0, 0x41, 0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e};
	registry.add("PowerGetActiveScheme", 2, [&allocator = context.allocator](ApiCall &call) {
		const auto copy = call[1] ? allocator.allocate(balanced.size()) : 0;
		if (copy)
			call.write(copy, balanced);
		if (call[1])
			call.store_pointer(call[1], copy);
		call.ret(copy ? 0 : call[1] ? error_out_of_memory : error_invalid_parameter);
	});
	registry.add("PowerSetActiveScheme", 2, [](ApiCall &call) { call.ret(call[1] && call.read(call[1], 16) == balanced ? 0 : error_file_not_found); });
	// PowerReadFriendlyName(root, plan, group, setting, buffer, its size in bytes)
	registry.add("PowerReadFriendlyName", 6, [](ApiCall &call) {
		const std::u16string name = u"Balanced";
		if (!call[1] || call[2] || call[3] || call.read(call[1], 16) != balanced) {
			call.ret(error_file_not_found);
			return;
		}
		if (!call[5]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const uint32_t capacity = call.load<uint32_t>(call[5]), size = uint32_t(name.size() + 1) * 2;
		call.store<uint32_t>(call[5], size);
		if (call[4] && capacity >= size)
			call.put_wide(call[4], name, name.size() + 1);
		call.ret(!call[4] || capacity >= size ? 0 : error_more_data);
	});
	// The plan has no settings of its own that a program could change the host's behaviour with.
	for (const char *name : {"PowerReadACValue", "PowerReadDCValue"})
		registry.add(name, 7, [](ApiCall &call) { call.ret(error_file_not_found); });
	registry.add("GetPwrCapabilities", 1, [&registry](ApiCall &call) {
		constexpr uint32_t capabilities = 4, size = 76;
		call.ret(call[0] && !serve(registry, call, "CallNtPowerInformation", {capabilities, 0, 0, call[0], size}));
	});
}

void register_profiles(ApiRegistry &registry)
{
	static constexpr std::pair<const char *, const char16_t *> folders[] = {{"GetProfilesDirectory", u"C:\\Users"}, {"GetDefaultUserProfileDirectory", u"C:\\Users\\Default"},
		{"GetAllUsersProfileDirectory", u"C:\\ProgramData"}};
	for (const bool wide : {true, false}) {
		const std::string letter = wide ? "W" : "A";
		for (const auto &[name, folder] : folders)
			registry.add(name + letter, 2, [path = std::u16string(folder), wide](ApiCall &call) {
				if (!call[1]) {
					call.fail(error_invalid_parameter);
					return;
				}
				const uint32_t capacity = call.load<uint32_t>(call[1]);
				call.store<uint32_t>(call[1], uint32_t(path.size() + 1));
				if (!call[0] || capacity <= path.size()) {
					call.fail(error_insufficient_buffer);
					return;
				}
				if (wide)
					call.put_wide(call[0], path, capacity);
				else
					call.put_narrow(call[0], to_ansi(path, 1252), capacity);
				call.ret(1);
			});
		registry.add("DeleteProfile" + letter, 3, [](ApiCall &call) { call.fail(error_access_denied); });
	}
	// Policy does not change while a program reads it: the section is always free.
	registry.add("EnterCriticalPolicySection", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("LeaveCriticalPolicySection", 1, [](ApiCall &call) { call.ret(call[0] != 0); });
}
