#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace raven {

// IFTYPE values as the interface table reports them.
inline constexpr uint32_t if_type_ethernet = 6, if_type_loopback = 24, if_type_wireless = 71;

// One of the host's network interfaces, as far as the guest is told about it: no address, only the identity the interface calls describe.
struct HostInterface {
	std::string name;
	uint32_t index = 0, mtu = 1500, type = if_type_ethernet, status = 2;
	uint8_t hardware[8]{};
	uint32_t hardware_length = 0;
};

// NET_LUID: the interface type in the top 16 bits and the interface's own index in the 24 bits below them; the low 24 are reserved.
inline uint64_t interface_luid(uint32_t type, uint32_t index) { return uint64_t(type & 0xffff) << 48 | uint64_t(index & 0xffffff) << 24; }

// The interfaces of the host, in the order the system lists them.
std::vector<HostInterface> host_interfaces();

// Bytes of a MIB_IFROW: a 256-character name, the identity and the counters, then a 256-byte description.
inline constexpr size_t mib_if_row_size = 860;

// A MIB_IFROW record of an interface. The counters stay zero: nothing here measures them, and a program that reads them reads what a
// freshly started interface reports.
std::vector<uint8_t> mib_if_row(const HostInterface &interface);

// Bytes of a MIB_IF_ROW2, the record GetIfTable2 and GetIfEntry2 give: the LUID, index and GUID, alias and description of 257 characters
// each, the addresses, the kinds and states, and the 64-bit speeds and counters. Its layout is the same for both pointer widths.
inline constexpr size_t mib_if_row2_size = 1352;

// A MIB_IF_ROW2 of an interface: the same interface mib_if_row describes, by the LUID and GUID the other calls give it. The counters stay
// zero.
std::vector<uint8_t> mib_if_row2(const HostInterface &interface);

}
