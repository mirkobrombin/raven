#include "kernel_context.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>

// The providers Winsock tells programs about: the protocols and name spaces it has, and the calls that would install others.

namespace raven {

namespace {

constexpr uint32_t wsaeacces = 10013, wsaefault = 10014, wsaeinval = 10022, wsaeopnotsupp = 10045, wsaenobufs = 10055, wsaservice_not_found = 10108,
	wsatype_not_found = 10109;

struct Protocol {
	uint32_t service_flags, catalog;
	bool version6;
	int32_t type, protocol;
	uint32_t message_size;
	const char *name;
};
constexpr Protocol protocols[] = {
	{0x20066, 1001, false, 1, 6, 0, "MSAFD Tcpip [TCP/IP]"},
	{0x20609, 1002, false, 2, 17, 0xfff7, "MSAFD Tcpip [UDP/IP]"},
	{0x20066, 1003, true, 1, 6, 0, "MSAFD Tcpip [TCP/IPv6]"},
	{0x20609, 1004, true, 2, 17, 0xfff7, "MSAFD Tcpip [UDP/IPv6]"},
};
constexpr std::array<uint8_t, 16> provider4{0xa0, 0x1a, 0x0f, 0xe7, 0x8b, 0xab, 0xcf, 0x11, 0x8c, 0xa3, 0x00, 0x80, 0x5f, 0x48, 0xa1, 0x92};
constexpr std::array<uint8_t, 16> provider6{0xc0, 0xb0, 0xea, 0xf9, 0xd4, 0x26, 0xd0, 0x11, 0xbb, 0xbf, 0x00, 0xaa, 0x00, 0x6c, 0x34, 0xe4};

std::vector<uint8_t> describe_protocol(const Protocol &protocol, bool wide)
{
	std::vector<uint8_t> info(wide ? 628 : 372);
	const auto put = [&info](size_t at, uint32_t value) { std::memcpy(info.data() + at, &value, 4); };
	put(0, protocol.service_flags);
	put(16, 0x8);
	std::memcpy(info.data() + 20, (protocol.version6 ? provider6 : provider4).data(), 16);
	put(36, protocol.catalog);
	put(40, 1);
	put(72, 2);
	put(76, protocol.version6 ? 23 : 2);
	put(80, protocol.version6 ? 28 : 16);
	put(84, protocol.version6 ? 28 : 16);
	put(88, uint32_t(protocol.type));
	put(92, uint32_t(protocol.protocol));
	put(108, protocol.message_size);
	for (size_t at = 0; protocol.name[at]; ++at) {
		if (wide)
			info[116 + at * 2] = uint8_t(protocol.name[at]);
		else
			info[116 + at] = uint8_t(protocol.name[at]);
	}
	return info;
}

// WSAEnumProtocols(protocols, buffer, length): the base TCP and UDP providers of IPv4 and IPv6, each as a WSAPROTOCOL_INFO with
// the service flags, provider identifiers and names the Microsoft provider publishes; a list of protocol numbers narrows them.
void enumerate_protocols(ApiCall &call, bool wide)
{
	std::vector<int32_t> wanted;
	if (call[0])
		for (uint64_t at = call[0];; at += 4) {
			const auto value = call.load<int32_t>(at);
			if (!value || wanted.size() == 64)
				break;
			wanted.push_back(value);
		}
	std::vector<uint8_t> bytes;
	size_t count = 0;
	for (const auto &protocol : protocols) {
		if (call[0] && std::find(wanted.begin(), wanted.end(), protocol.protocol) == wanted.end())
			continue;
		const auto info = describe_protocol(protocol, wide);
		bytes.insert(bytes.end(), info.begin(), info.end());
		++count;
	}
	const uint32_t capacity = call[2] ? call.load<uint32_t>(call[2]) : 0;
	if (!call[2]) {
		call.fail(wsaefault, UINT64_MAX);
		return;
	}
	if (!call[1] || capacity < bytes.size()) {
		call.store<uint32_t>(call[2], uint32_t(bytes.size()));
		call.fail(wsaenobufs, UINT64_MAX);
		return;
	}
	call.write(call[1], bytes);
	call.ret(count);
}

}
