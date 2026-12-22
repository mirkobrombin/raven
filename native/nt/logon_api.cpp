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
