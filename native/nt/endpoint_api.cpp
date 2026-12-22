#include "interfaces.h"
#include "kernel_context.h"
#include "network_tables.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cstring>
#include <initializer_list>
#include <tuple>

// The TCP and UDP endpoints of the host and the counters of its protocols, as iphlpapi lists them.

namespace raven {

namespace {

constexpr uint32_t error_not_supported = 50, error_invalid_parameter = 87, error_insufficient_buffer = 122;

enum class Owner { none, process, module };

// A row of an endpoint table, field by field.
struct EndpointRow {
	std::vector<uint8_t> bytes{};

	EndpointRow &number(uint32_t value)
	{
		const auto *first = reinterpret_cast<const uint8_t *>(&value);
		bytes.insert(bytes.end(), first, first + 4);
		return *this;
	}
	// The address, with a scope behind one of IPv6, and the port in network order.
	EndpointRow &place(bool v6, const NetworkAddress &address, uint32_t port)
	{
		bytes.insert(bytes.end(), address.begin(), address.begin() + (v6 ? 16 : 4));
		if (v6)
			number(0);
		return number(htons(uint16_t(port)));
	}
	EndpointRow &zeros(size_t count)
	{
		bytes.insert(bytes.end(), count, 0);
		return *this;
	}
	EndpointRow &align(size_t size)
	{
		return zeros((size - bytes.size() % size) % size);
	}
};

// MIB_TCPROW and MIB_TCP6ROW with what the kind of table adds: the process, or the process, a time and sixteen numbers of the module.
// The IPv6 rows with an owner have the state after the addresses.
EndpointRow tcp_row(const HostEndpoint &entry, bool v6, Owner owner, bool offload)
{
	EndpointRow row;
	const bool state_last = v6 && (owner != Owner::none || offload);
	if (!state_last)
		row.number(entry.state);
	row.place(v6, entry.local, entry.local_port).place(v6, entry.remote, entry.state == 2 ? 0 : entry.remote_port);
	if (state_last)
		row.number(entry.state);
	if (owner != Owner::none || offload)
		row.number(entry.pid);
	// MIB_TCPROW2 ends with whether the connection is offloaded to the network card (TcpConnectionOffloadStateInHost).
	if (offload)
		row.number(0);
	if (owner == Owner::module)
		row.align(8).zeros(8 + 16 * 8);
	return row;
}

EndpointRow udp_row(const HostEndpoint &entry, bool v6, Owner owner)
{
	EndpointRow row;
	row.place(v6, entry.local, entry.local_port);
	if (owner != Owner::none)
		row.number(entry.pid);
	if (owner == Owner::module)
		row.align(8).zeros(8 + 8 + 16 * 8);
	return row;
}

std::vector<HostEndpoint> endpoints(bool udp, bool v6, bool sorted)
{
	auto entries = host_endpoints(udp, v6);
	if (sorted)
		std::sort(entries.begin(), entries.end(), [](const HostEndpoint &a, const HostEndpoint &b) {
			return std::tie(a.local, a.local_port, a.remote, a.remote_port) < std::tie(b.local, b.local_port, b.remote, b.remote_port);
		});
	return entries;
}
