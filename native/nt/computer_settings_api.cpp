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

void register_network_user(ApiRegistry &registry, KernelContext &context)
{
	for (const bool wide : {true, false}) {
		const std::string letter = wide ? "W" : "A";
		registry.add("WNetGetUser" + letter, 3, [&context, wide](ApiCall &call) {
			const auto user = context.paths.user_name();
			// Only the computer itself is there without a connection; the calls give their error and leave it for the thread too.
			const uint32_t capacity = call[2] ? call.load<uint32_t>(call[2]) : 0;
			const uint32_t status = call[0] ? error_not_connected : !call[2] ? error_invalid_parameter : !call[1] || capacity <= user.size() ? error_more_data : 0;
			if (status == error_more_data)
				call.store<uint32_t>(call[2], uint32_t(user.size() + 1));
			if (status) {
				call.fail(status, status);
				return;
			}
			if (wide)
				call.put_wide(call[1], user, capacity);
			else
				call.put_narrow(call[1], to_ansi(user, 1252), capacity);
			call.ret(0);
		});
		// WNetGetLastError(error, text, room, provider, room): no provider has reported any.
		registry.add("WNetGetLastError" + letter, 5, [wide](ApiCall &call) {
			if (!call[0]) {
				call.ret(error_invalid_parameter);
				return;
			}
			call.store<uint32_t>(call[0], 0);
			for (const size_t index : {1, 3})
				if (call[index] && call.u32(index + 1)) {
					if (wide)
						call.store<uint16_t>(call[index], 0);
					else
						call.store<uint8_t>(call[index], 0);
				}
			call.ret(0);
		});
	}
	// RasEnumEntries(reserved, phone book, entries, size, count)
	registry.add("RasEnumEntriesW", 5, [](ApiCall &call) {
		if (call[4])
			call.store<uint32_t>(call[4], 0);
		call.ret(call[4] ? 0 : error_invalid_parameter);
	});
	registry.add("RasGetErrorStringW", 3, [](ApiCall &call) {
		if (!call[1] || !call.u32(2)) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto text = u"Remote access error " + widen_ascii(std::to_string(call.u32(0)));
		call.put_wide(call[1], text, call.u32(2));
		call.ret(text.size() < call.u32(2) ? 0 : error_insufficient_buffer);
	});
}

void register_cipher_suites(ApiRegistry &registry, KernelContext &context)
{
	auto &allocator = context.allocator;
	registry.add("BCryptFreeBuffer", 1, [&allocator](ApiCall &call) {
		if (call[0])
			allocator.release(call[0]);
	});
	// BCryptEnumContextFunctions(table, context, interface, size, functions): the suites of the schannel interface in the order of
	// preference, as a list with its number.
	registry.add("BCryptEnumContextFunctions", 5, [&allocator](ApiCall &call) {
		static constexpr const char16_t *suites[] = {u"TLS_AES_256_GCM_SHA384", u"TLS_AES_128_GCM_SHA256", u"TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384",
			u"TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256", u"TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384", u"TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256",
			u"TLS_ECDHE_ECDSA_WITH_AES_256_CBC_SHA384", u"TLS_ECDHE_ECDSA_WITH_AES_128_CBC_SHA256", u"TLS_ECDHE_RSA_WITH_AES_256_CBC_SHA384",
			u"TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA256", u"TLS_RSA_WITH_AES_256_GCM_SHA384", u"TLS_RSA_WITH_AES_128_GCM_SHA256"};
		constexpr uint32_t status_not_found = 0xc0000225, status_invalid_parameter = 0xc000000d, status_no_memory = 0xc0000017, status_buffer_too_small = 0xc0000023,
			schannel = 0x00010002;
		if (!call[1] || !call[3] || !call[4]) {
			call.ret(status_invalid_parameter);
			return;
		}
		if (call.u32(2) != schannel || !equal_fold(call.wide(call[1], 256), u"SSL")) {
			call.ret(status_not_found);
			return;
		}
		// The list goes to a buffer of the program's only when it brings one; none of the documented uses does.
		if (call.load_pointer(call[4])) {
			call.ret(status_buffer_too_small);
			return;
		}
		RecordBlock block(call.pointer_width());
		block.number(uint32_t(std::size(suites))).next().end();
		for (const auto *suite : suites)
			block.text(suite);
		const auto made = block.place(call, allocator);
		call.store_pointer(call[4], made);
		call.store<uint32_t>(call[3], uint32_t(2 + std::size(suites)) * uint32_t(call.pointer_width()));
		call.ret(made ? 0 : status_no_memory);
	});
}

}

void register_computer_settings_api(ApiRegistry &registry, KernelContext &context)
{
	register_power_plan(registry, context);
	register_profiles(registry);
	register_network_user(registry, context);
	register_cipher_suites(registry, context);
}

}
