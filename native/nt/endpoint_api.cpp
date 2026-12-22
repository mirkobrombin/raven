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

std::vector<uint8_t> table_of(const std::vector<EndpointRow> &rows, bool wide)
{
	EndpointRow table;
	table.number(uint32_t(rows.size()));
	// The rows with a time start at a multiple of its size.
	if (wide)
		table.number(0);
	for (const auto &row : rows)
		table.bytes.insert(table.bytes.end(), row.bytes.begin(), row.bytes.end());
	return table.bytes;
}

// The table goes into the buffer when it fits; the size it needs is told either way.
void give(ApiCall &call, uint64_t buffer, uint64_t size, const std::vector<uint8_t> &table)
{
	if (!size) {
		call.ret(error_invalid_parameter);
		return;
	}
	const auto capacity = call.load<uint32_t>(size);
	call.store<uint32_t>(size, uint32_t(table.size()));
	if (!buffer || capacity < table.size()) {
		call.ret(error_insufficient_buffer);
		return;
	}
	call.write(buffer, table);
	call.ret(0);
}

}

void register_endpoint_api(ApiRegistry &registry, KernelContext &context)
{
	const auto tcp_table = [](bool v6, Owner owner, bool offload, bool sorted, bool listeners = true, bool connections = true) {
		std::vector<EndpointRow> rows;
		for (const auto &entry : endpoints(false, v6, sorted))
			if (entry.state == 2 ? listeners : connections)
				rows.push_back(tcp_row(entry, v6, owner, offload));
		return table_of(rows, owner == Owner::module);
	};
	const auto udp_table = [](bool v6, Owner owner, bool sorted) {
		std::vector<EndpointRow> rows;
		for (const auto &entry : endpoints(true, v6, sorted))
			rows.push_back(udp_row(entry, v6, owner));
		return table_of(rows, owner == Owner::module);
	};
	// GetExtendedTcpTable(table, size, sorted, family, class, reserved): the classes are three kinds of owner, each with the listeners, the
	// connections or all.
	registry.add("GetExtendedTcpTable", 6, [tcp_table](ApiCall &call) {
		const uint32_t family = call.u32(3), kind = call.u32(4);
		if (!call[1] || (family != windows_inet && family != windows_inet6) || kind > 8) {
			call.ret(error_invalid_parameter);
			return;
		}
		// The plain rows exist for IPv4 alone.
		if (family == windows_inet6 && kind < 3) {
			call.ret(error_not_supported);
			return;
		}
		const auto owner = kind < 3 ? Owner::none : kind < 6 ? Owner::process : Owner::module;
		give(call, call[0], call[1], tcp_table(family == windows_inet6, owner, false, call.u32(2) != 0, kind % 3 != 1, kind % 3 != 0));
	});
	registry.add("GetExtendedUdpTable", 6, [udp_table](ApiCall &call) {
		const uint32_t family = call.u32(3), kind = call.u32(4);
		if (!call[1] || (family != windows_inet && family != windows_inet6) || kind > 2) {
			call.ret(error_invalid_parameter);
			return;
		}
		give(call, call[0], call[1], udp_table(family == windows_inet6, kind == 0 ? Owner::none : kind == 1 ? Owner::process : Owner::module, call.u32(2) != 0));
	});
	for (const bool v6 : {false, true}) {
		registry.add(v6 ? "GetTcp6Table" : "GetTcpTable", 3, [=](ApiCall &call) { give(call, call[0], call[1], tcp_table(v6, Owner::none, false, call.u32(2) != 0)); });
		registry.add(v6 ? "GetTcp6Table2" : "GetTcpTable2", 3, [=](ApiCall &call) { give(call, call[0], call[1], tcp_table(v6, Owner::none, true, call.u32(2) != 0)); });
		registry.add(v6 ? "GetUdp6Table" : "GetUdpTable", 3, [=](ApiCall &call) { give(call, call[0], call[1], udp_table(v6, Owner::none, call.u32(2) != 0)); });
	}
	// The older forms give a table in a block of the heap named: (table, sorted, heap, flags), and the family last where it is asked for.
	const auto allocated = [&context](ApiCall &call, const std::vector<uint8_t> &table) {
		const auto block = context.allocator.allocate(table.size(), false);
		if (!block) {
			call.ret(8);
			return;
		}
		call.write(block, table);
		call.store_pointer(call[0], block);
		call.ret(0);
	};
	registry.add("AllocateAndGetTcpTableFromStack", 4, [=](ApiCall &call) { allocated(call, tcp_table(false, Owner::none, false, call.u32(1) != 0)); });
	registry.add("AllocateAndGetUdpTableFromStack", 4, [=](ApiCall &call) { allocated(call, udp_table(false, Owner::none, call.u32(1) != 0)); });
	registry.add("AllocateAndGetTcpExTableFromStack", 5, [=](ApiCall &call) {
		allocated(call, tcp_table(call.u32(4) == windows_inet6, Owner::process, false, call.u32(1) != 0));
	});
	registry.add("AllocateAndGetUdpExTableFromStack", 5, [=](ApiCall &call) {
		allocated(call, udp_table(call.u32(4) == windows_inet6, Owner::process, call.u32(1) != 0));
	});
	// Which service or component of the process owns an endpoint is not known, and closing one of another program is not allowed.
	for (const auto *name : {"GetOwnerModuleFromTcpEntry", "GetOwnerModuleFromTcp6Entry", "GetOwnerModuleFromUdpEntry", "GetOwnerModuleFromUdp6Entry"})
		registry.add(name, 4, [](ApiCall &call) { call.ret(1168); });
