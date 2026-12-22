#include "access_token.h"
#include "record_block.h"

#include <ctime>

#include <unistd.h>

// The local security authority's side of secur32.dll: one session, that of the user the program runs as, whose account the host has already
// checked. Nobody logs on through it and no package takes messages.

namespace raven {

namespace {

constexpr uint32_t error_none_mapped = 1332;
constexpr uint32_t status_invalid_parameter = 0xc000000d, status_no_memory = 0xc0000017, status_no_such_session = 0xc000005f, status_privilege_not_held = 0xc0000061,
	status_logon_failure = 0xc000006d, status_no_such_package = 0xc00000fe;
constexpr uint64_t session_id = 0x186a0;

std::string counted_name(ApiCall &call, uint64_t address)
{
	const auto bytes = address ? call.read(call.load_pointer(address + call.pointer_width()), call.load<uint16_t>(address)) : std::vector<uint8_t>();
	return {bytes.begin(), bytes.end()};
}

// SECURITY_LOGON_SESSION_DATA of the session; the structure about the last logon in its middle ends on eight bytes.
void describe_session(RecordBlock &block, uint32_t size, const std::u16string &user, const std::u16string &computer)
{
	constexpr uint32_t interactive = 2;
	constexpr uint64_t windows_epoch = 116444736000000000ULL, never = 0x7fffffffffffffffULL;
	timespec up{};
	clock_gettime(CLOCK_BOOTTIME, &up);
	const uint64_t began = windows_epoch + uint64_t(std::time(nullptr) - up.tv_sec) * 10000000;
	block.number(size).numbers({uint32_t(session_id), uint32_t(session_id >> 32)});
	block.counted(user).counted(computer).counted(u"NTLM").numbers({interactive, 1}).bytes(user_sid()).large(began);
	block.counted(computer).counted(u"").counted(u"").number(0).large(began).large(0).numbers({0, 0});
	block.counted(u"").counted(u"").counted(u"").counted(u"");
	block.large(never).large(never).large(began).large(began).large(never);
}

}

void register_logon_api(ApiRegistry &registry, KernelContext &context)
{
	auto &allocator = context.allocator;
	registry.add("LsaConnectUntrusted", 1, [](ApiCall &call) {
		if (call[0])
			call.store_pointer(call[0], 1);
		call.ret(call[0] ? 0 : status_invalid_parameter);
	});
	registry.add("LsaRegisterLogonProcess", 3, [](ApiCall &call) { call.ret(status_privilege_not_held); });
	registry.add("LsaDeregisterLogonProcess", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("LsaFreeReturnBuffer", 1, [&allocator](ApiCall &call) {
		if (call[0])
			allocator.release(call[0]);
		call.ret(0);
	});
	registry.add("LsaLookupAuthenticationPackage", 3, [](ApiCall &call) {
		static constexpr std::pair<std::string_view, uint32_t> packages[] = {{"MICROSOFT_AUTHENTICATION_PACKAGE_V1_0", 0}, {"Negotiate", 1}, {"Kerberos", 2}, {"NTLM", 0}};
		const auto name = counted_name(call, call[1]);
		for (const auto &[known, number] : packages)
			if (name == known && call[2]) {
				call.store<uint32_t>(call[2], number);
				call.ret(0);
				return;
			}
		call.ret(status_no_such_package);
	});
	// LsaCallAuthenticationPackage(authority, package, message, size, answer, its size, status): the package has no tickets or keys.
	registry.add("LsaCallAuthenticationPackage", 7, [](ApiCall &call) {
		if (call[4])
			call.store_pointer(call[4], 0);
		if (call[5])
			call.store<uint32_t>(call[5], 0);
		if (call[6])
			call.store<uint32_t>(call[6], status_no_such_session);
		call.ret(0);
	});
	registry.add("LsaLogonUser", 14, [](ApiCall &call) { call.ret(status_logon_failure); });
	registry.add("LsaEnumerateLogonSessions", 2, [&allocator](ApiCall &call) {
		RecordBlock block(call.pointer_width());
		block.numbers({uint32_t(session_id), uint32_t(session_id >> 32)});
		const auto made = call[0] && call[1] ? block.place(call, allocator) : 0;
		if (made) {
			call.store<uint32_t>(call[0], 1);
			call.store_pointer(call[1], made);
		}
		call.ret(made ? 0 : call[0] && call[1] ? status_no_memory : status_invalid_parameter);
	});
	registry.add("LsaGetLogonSessionData", 2, [&context, &allocator](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.ret(status_invalid_parameter);
			return;
		}
		call.store_pointer(call[1], 0);
		if (const auto id = call.read(call[0], 8); std::memcmp(id.data(), &session_id, 8)) {
			call.ret(status_no_such_session);
			return;
		}
		char host[256] = {};
		::gethostname(host, sizeof host - 1);
		const auto end = std::string_view(host).substr(0, std::string_view(host).find('.'));
		RecordBlock block(call.pointer_width());
		describe_session(block, call.pointer_width() == 8 ? 272 : 184, context.paths.user_name(), std::u16string(end.begin(), end.end()));
		const auto made = block.place(call, allocator);
		call.store_pointer(call[1], made);
		call.ret(made ? 0 : status_no_memory);
	});
	for (const char *name : {"LsaRegisterPolicyChangeNotification", "LsaUnregisterPolicyChangeNotification"})
		registry.add(name, 2, [](ApiCall &call) { call.ret(0); });
	// Names in the forms of a directory: the computer belongs to none.
	for (const char *name : {"TranslateNameW", "TranslateNameA"})
		registry.add(name, 5, [](ApiCall &call) { call.fail(error_none_mapped); });
}

}
