#pragma once

#include "api.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// What the host's network tables hold, for the calls of iphlpapi that list it: endpoints, addresses, routes, neighbours and counters.

namespace raven {

class GuestAllocator;

// The family numbers of Windows, which differ from the host's for IPv6.
inline constexpr uint32_t windows_inet = 2, windows_inet6 = 23;

// An address of either family, in network order; one of IPv4 is in the first four bytes.
using NetworkAddress = std::array<uint8_t, 16>;

// One TCP or UDP endpoint, with the process that holds the socket when this user runs it.
struct HostEndpoint {
	NetworkAddress local{}, remote{};
	// The state is a MIB_TCP_STATE; UDP has none.
	uint32_t local_port = 0, remote_port = 0, state = 0, pid = 0;
};
std::vector<HostEndpoint> host_endpoints(bool udp, bool v6);

struct HostAddress {
	uint32_t family = windows_inet, interface = 0, scope = 0;
	NetworkAddress address{};
	uint8_t prefix = 0;
};
// The addresses of a family, or of both for zero.
std::vector<HostAddress> host_addresses(uint32_t family);

struct HostRoute {
	uint32_t family = windows_inet, interface = 0, metric = 0;
	NetworkAddress destination{}, gateway{};
	uint8_t prefix = 0;
	// Whether the way there leads through the gateway.
	bool indirect = false, loopback = false;
};
std::vector<HostRoute> host_routes(uint32_t family);

struct HostNeighbour {
	uint32_t family = windows_inet, interface = 0;
	NetworkAddress address{};
	std::vector<uint8_t> hardware{};
	// The kernel's NUD_* state.
	uint32_t state = 0;
};
std::vector<HostNeighbour> host_neighbours(uint32_t family);

// The counters /proc/net/snmp gives for IPv4 and /proc/net/snmp6 for IPv6, by the name they have there: "TcpInSegs", "Ip6InReceives".
std::map<std::string, uint64_t> host_counters();

// A SOCKADDR_INET, 28 bytes for either family.
std::array<uint8_t, 28> socket_address(uint32_t family, const NetworkAddress &address, uint32_t port = 0, uint32_t scope = 0);

// Hands out a table whose count comes first and whose rows start at offset 8, in a block that FreeMibTable releases.
void give_mib_table(ApiCall &call, GuestAllocator &allocator, uint64_t output, const std::vector<std::vector<uint8_t>> &rows);

}
